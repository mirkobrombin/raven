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

int member_index(const WCHAR *name, BOOL exact)
{
	int low = 0, high = MEMBER_COUNT;
	while (low < high) {
		const int middle = (low + high) / 2, order = CompareStringOrdinal(member_names[middle], -1, name, -1, TRUE) - CSTR_EQUAL;
		if (!order)
			return !exact || !lstrcmpW(member_names[middle], name) ? middle : -1;
		if (order < 0)
			low = middle + 1;
		else
			high = middle;
	}
	return -1;
}

/* The row a class has for a member. The tables are looked through once for each class. */
static const member *member_row(class_info *kind, int index)
{
	int table;
	const member *row;
	if (!kind->map) {
		const member **const map = allocate(MEMBER_COUNT * sizeof *map);
		if (!map)
			return NULL;
		for (table = 0; kind->members[table]; ++table)
			for (row = kind->members[table]; row->name; ++row) {
				const int place = member_index(row->name, FALSE);
				if (place >= 0 && !map[place])
					map[place] = row;
			}
		kind->map = map;
	}
	return kind->map[index];
}

static BOOL id_by_member(const object *self, int index, DISPID *id)
{
	int table, row;
	for (table = 0; self->kind->faces[table]; ++table)
		for (row = 0; row < self->kind->faces[table]->count; ++row)
			if (self->kind->faces[table]->members[row].member == index) {
				*id = self->kind->faces[table]->members[row].id;
				return TRUE;
			}
	return FALSE;
}

static BOOL is_event(const object *self, int index)
{
	return self->kind->hears && !StrCmpNW(member_names[index], L"on", 2) && lstrcmpW(member_names[index], L"onLine");
}

static BOOL has_member(object *self, int index)
{
	DISPID id;
	return member_row(self->kind, index) || is_event(self, index) || (self->kind->read_any && id_by_member(self, index, &id));
}

HRESULT object_read(object *self, int index, VARIANT *out)
{
	const member *const row = member_row(self->kind, index);
	VariantInit(out);
	if (self->kind->prepare)
		self->kind->prepare(self, index);
	if (row && row->get)
		return row->get(self, out);
	if (row && row->attribute)
		return reflect_get((node *)self, row, out);
	if (!row && self->kind->read_any)
		return self->kind->read_any(self, member_names[index], out);
	return is_event(self, index) ? event_get(self, member_names[index], out) : E_NOTIMPL;
}

HRESULT object_write(object *self, int index, VARIANT *value)
{
	const member *const row = member_row(self->kind, index);
	if (self->kind->prepare)
		self->kind->prepare(self, index);
	if (row && row->put)
		return row->put(self, value);
	if (row && row->attribute && row->kind)
		return reflect_put((node *)self, row, value);
	if (!row && self->kind->write_any)
		return self->kind->write_any(self, member_names[index], value);
	return is_event(self, index) ? event_put(self, member_names[index], value) : E_NOTIMPL;
}
