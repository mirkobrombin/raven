/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: objects, and the ways to their members: by name, by number and through the generated interfaces. */
#include "page.h"

/* The numbers of names an object got from scripts or from the page begin here, above all those of the interfaces. */
enum { EXTRA_IDS = 0x4000000 };

/* ---- objects ---- */

void *object_create(class_info *kind, size_t size)
{
	int count = 0, index;
	object *self;
	size = (size + 15) & ~(size_t)15;
	while (kind->faces[count])
		++count;
	if (!(self = allocate(size + (count + 1) * sizeof(slot))))
		return NULL;
	self->kind = kind;
	self->references = 1;
	self->slots = (slot *)((BYTE *)self + size);
	/* The first slot is the object's identity and its IDispatchEx. */
	self->slots[0].methods = face_dispatch.methods;
	self->slots[0].owner = self;
	for (index = 0; index < count; ++index) {
		self->slots[index + 1].methods = kind->faces[index]->methods;
		self->slots[index + 1].owner = self;
	}
	InterlockedIncrement(&objects);
	return self;
}

void object_add(object *self) { InterlockedIncrement(&self->references); }

void object_drop(object *self)
{
	int index;
	if (!self || InterlockedDecrement(&self->references))
		return;
	/* The object is whole while its own part goes, whatever is called from there. */
	self->references = 0x10000;
	if (self->kind->destroy)
		self->kind->destroy(self);
	drop_listeners(self);
	for (index = 0; index < self->extra_count; ++index) {
		release_memory(self->extras[index].name);
		VariantClear(&self->extras[index].value);
	}
	release_memory(self->extras);
	release_memory(self);
	InterlockedDecrement(&objects);
}

HRESULT object_query(object *self, REFIID riid, void **out)
{
	int index;
	*out = NULL;
	if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDispatch) || IsEqualGUID(riid, &IID_IDispatchEx))
		*out = &self->slots[0];
	for (index = 0; !*out && self->kind->faces[index]; ++index)
		if (IsEqualGUID(riid, self->kind->faces[index]->iid))
			*out = &self->slots[index + 1];
	if (!*out && self->kind->events)
		return connections_query(self, riid, out);
	if (!*out)
		return E_NOINTERFACE;
	object_add(self);
	return S_OK;
}

IDispatch *object_dispatch(object *self) { return (IDispatch *)&self->slots[0]; }

object *object_from(IUnknown *any)
{
	object *found = NULL;
	IUnknown *own;
	if (!any || FAILED(IUnknown_QueryInterface(any, &IID_IUnknown, (void **)&own)))
		return NULL;
	if (((slot *)own)->methods == face_dispatch.methods)
		found = owner_of(own);
	IUnknown_Release(own);
	return found;
}

/* ---- members ---- */
