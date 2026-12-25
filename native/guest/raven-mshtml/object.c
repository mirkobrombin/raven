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

HRESULT object_call(object *self, int index, VARIANT *args, int count, VARIANT *out)
{
	const member *const row = member_row(self->kind, index);
	VARIANT ignored;
	HRESULT status;
	VariantInit(&ignored);
	if (out)
		VariantInit(out);
	if (self->kind->prepare)
		self->kind->prepare(self, index);
	status = row && row->call ? row->call(self, args, count, out ? out : &ignored) : E_NOTIMPL;
	VariantClear(&ignored);
	return status;
}

/* ---- names of an object's own ---- */

static int find_extra(const object *self, const WCHAR *name, BOOL exact)
{
	int index;
	for (index = 0; index < self->extra_count; ++index)
		if (exact ? !lstrcmpW(self->extras[index].name, name) : !lstrcmpiW(self->extras[index].name, name))
			return index;
	return -1;
}

static int add_extra(object *self, const WCHAR *name, BOOL found)
{
	extra *const grown = resize(self->extras, (self->extra_count + 1) * sizeof *grown);
	WCHAR *const own = copy_text(name);
	if (grown)
		self->extras = grown;
	if (!grown || !own) {
		release_memory(own);
		return -1;
	}
	grown[self->extra_count].name = own;
	grown[self->extra_count].found = found;
	VariantInit(&grown[self->extra_count].value);
	return self->extra_count++;
}

static HRESULT read_extra(object *self, int index, VARIANT *out)
{
	extra *const one = self->extras + index;
	if (one->found && self->kind->find) {
		VariantInit(out);
		if (self->kind->find(self, one->name, out))
			return S_OK;
		/* What the page no longer has may still have been set here. */
	}
	return VariantCopyInd(out, &one->value);
}

static HRESULT write_extra(object *self, int index, VARIANT *value)
{
	if (self->kind->store) {
		const HRESULT status = self->kind->store(self, self->extras[index].name, value);
		if (status != S_FALSE)
			return status;
	}
	self->extras[index].found = FALSE;
	return VariantCopyInd(&self->extras[index].value, value);
}

BOOL object_own(object *self, const WCHAR *name, VARIANT *out)
{
	const int index = find_extra(self, name, FALSE);
	return index >= 0 && !self->extras[index].found && self->extras[index].value.vt != VT_EMPTY && SUCCEEDED(VariantCopyInd(out, &self->extras[index].value));
}

HRESULT object_read_name(object *self, const WCHAR *name, VARIANT *out)
{
	const int index = member_index(name, FALSE), own = find_extra(self, name, FALSE);
	VariantInit(out);
	if (index >= 0 && has_member(self, index))
		return object_read(self, index, out);
	if (own >= 0)
		return read_extra(self, own, out);
	return self->kind->find && self->kind->find(self, name, out) ? S_OK : DISP_E_UNKNOWNNAME;
}

HRESULT object_write_name(object *self, const WCHAR *name, VARIANT *value)
{
	const int index = member_index(name, FALSE);
	int own;
	if (index >= 0 && has_member(self, index))
		return object_write(self, index, value);
	own = find_extra(self, name, FALSE);
	if (own < 0)
		own = add_extra(self, name, FALSE);
	return own < 0 ? E_OUTOFMEMORY : write_extra(self, own, value);
}

/* ---- numbers ---- */

/* The member an object has under a number, from the first interface that has it. */
static int member_by_id(const object *self, DISPID id)
{
	int table, row;
	for (table = 0; self->kind->faces[table]; ++table)
		for (row = 0; row < self->kind->faces[table]->count; ++row)
			if (self->kind->faces[table]->members[row].id == id)
				return self->kind->faces[table]->members[row].member;
	return -1;
}

/* Members no interface of the object has are numbered by their place in the table of names. */
enum { MEMBER_IDS = 0x3000000 };

static HRESULT find_id(object *self, const WCHAR *name, BOOL exact, BOOL make, DISPID *id)
{
	const int index = member_index(name, exact);
	int own;
	VARIANT value;
	if (index >= 0 && has_member(self, index)) {
		if (!id_by_member(self, index, id))
			*id = MEMBER_IDS + index;
		return S_OK;
	}
	if ((own = find_extra(self, name, exact)) >= 0) {
		*id = EXTRA_IDS + own;
		return S_OK;
	}
	VariantInit(&value);
	if (self->kind->has ? self->kind->has(self, name) : self->kind->find && self->kind->find(self, name, &value)) {
		VariantClear(&value);
		own = add_extra(self, name, TRUE);
	} else if (make) {
		own = add_extra(self, name, FALSE);
	} else {
		*id = DISPID_UNKNOWN;
		return DISP_E_UNKNOWNNAME;
	}
	if (own < 0)
		return E_OUTOFMEMORY;
	*id = EXTRA_IDS + own;
	return S_OK;
}

/* Gives a value for a call that has arguments beyond it: an item of a list or the call of a function. */
static HRESULT apply(VARIANT *value, VARIANT *args, int count, VARIANT *out)
{
	IDispatch *const to = dispatch_of(value);
	DISPPARAMS params = {NULL, NULL, count, 0};
	VARIANT *turned;
	HRESULT status;
	int index;
	if (!to)
		return DISP_E_MEMBERNOTFOUND;
	if (!(turned = allocate((count + 1) * sizeof *turned)))
		return E_OUTOFMEMORY;
	for (index = 0; index < count; ++index)
		turned[count - 1 - index] = args[index];
	params.rgvarg = turned;
	status = IDispatch_Invoke(to, DISPID_VALUE, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD | DISPATCH_PROPERTYGET, &params, out, NULL, NULL);
	release_memory(turned);
	return status;
}

static HRESULT read_with(HRESULT status, VARIANT *value, VARIANT *args, int count, VARIANT *out)
{
	if (SUCCEEDED(status) && count) {
		VARIANT result;
		VariantInit(&result);
		status = apply(value, args, count, &result);
		VariantClear(value);
		*value = result;
	}
	if (SUCCEEDED(status) && out)
		*out = *value;
	else
		VariantClear(value);
	return status;
}

static HRESULT invoke_member(object *self, int index, WORD flags, VARIANT *args, int count, VARIANT *out)
{
	const member *const row = member_row(self->kind, index);
	if (flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF)) {
		VARIANT list;
		IDispatchEx *to;
		HRESULT status;
		if (count == 1)
			return object_write(self, index, args);
		/* An item of a list the member gives: the new value comes last. */
		if (count != 2 || FAILED(status = object_read(self, index, &list)))
			return DISP_E_BADPARAMCOUNT;
		status = DISP_E_MEMBERNOTFOUND;
		if (dispatch_of(&list) && SUCCEEDED(IDispatch_QueryInterface(dispatch_of(&list), &IID_IDispatchEx, (void **)&to))) {
			BSTR name = text_of(args);
			DISPID id;
			if (SUCCEEDED(status = IDispatchEx_GetDispID(to, name, fdexNameEnsure, &id))) {
				DISPID put = DISPID_PROPERTYPUT;
				DISPPARAMS params = {args + 1, &put, 1, 1};
				status = IDispatchEx_InvokeEx(to, id, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYPUT, &params, NULL, NULL, NULL);
			}
			SysFreeString(name);
			IDispatchEx_Release(to);
		}
		VariantClear(&list);
		return status;
	}
	if (row && row->call && (flags & (DISPATCH_METHOD | DISPATCH_CONSTRUCT) || count))
		return object_call(self, index, args, count, out);
	{
		VARIANT value;
		const HRESULT status = object_read(self, index, &value);
		/* A function kept in a property, such as a handler, is called with its arguments. */
		if (SUCCEEDED(status) && flags == DISPATCH_METHOD && is_event(self, index) && dispatch_of(&value)) {
			const HRESULT called = call_function(dispatch_of(&value), object_dispatch(self), args, count, out);
			VariantClear(&value);
			return called;
		}
		return read_with(status, &value, args, count, out);
	}
}

static HRESULT invoke_extra(object *self, int index, WORD flags, VARIANT *args, int count, VARIANT *out)
{
	VARIANT value;
	HRESULT status;
	if (index >= self->extra_count)
		return DISP_E_MEMBERNOTFOUND;
	if (flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF))
		return count == 1 ? write_extra(self, index, args) : DISP_E_BADPARAMCOUNT;
	if (self->extras[index].found && self->kind->call && flags & DISPATCH_METHOD &&
		(status = self->kind->call(self, self->extras[index].name, flags, args, count, out)) != S_FALSE)
		return status;
	VariantInit(&value);
	if (FAILED(status = read_extra(self, index, &value)))
		return status;
	if (flags == DISPATCH_METHOD || (flags & DISPATCH_METHOD && dispatch_of(&value) && !object_from((IUnknown *)dispatch_of(&value)))) {
		status = dispatch_of(&value) ? call_function(dispatch_of(&value), object_dispatch(self), args, count, out) : DISP_E_MEMBERNOTFOUND;
		VariantClear(&value);
		return status;
	}
	return read_with(S_OK, &value, args, count, out);
}
