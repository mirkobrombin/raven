/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The objects of a file, the references between them, and the walk over them. */
#include "d3dxof.h"

static HRESULT give_name(const x_object *own, char *out, DWORD *size)
{
	const char *const name = own && own->name && !own->is_reference ? own->name : "";
	const DWORD wanted = *name ? (DWORD)strlen(name) + 1 : 0;
	if (!size || (out && wanted > *size))
		return DXFILEERR_BADVALUE;
	/* An object without a name says so in a text that has room for it. */
	if (out && (wanted || *size))
		memcpy(out, name, wanted ? wanted : 1);
	*size = wanted;
	return DXFILE_OK;
}

static HRESULT give_id(const x_object *own, GUID *out)
{
	if (!out)
		return DXFILEERR_BADVALUE;
	*out = own->has_id && !own->is_reference ? own->id : GUID_NULL;
	return DXFILE_OK;
}

/* ---- a reference ---- */

typedef struct {
	IDirectXFileDataReference IDirectXFileDataReference_iface;
	LONG references;
	x_file *file;
	x_object *own;
} reference;

static void reference_free(reference *self)
{
	x_release(self->file);
	FREE(self);
}

COUNTED(reference, reference, IDirectXFileDataReference, &IID_IDirectXFileObject, &IID_IDirectXFileDataReference)

static HRESULT WINAPI reference_name(IDirectXFileDataReference *iface, char *out, DWORD *size)
{
	return give_name(((reference *)iface)->own, out, size);
}

static HRESULT WINAPI reference_id(IDirectXFileDataReference *iface, GUID *out)
{
	return give_id(((reference *)iface)->own, out);
}

static HRESULT WINAPI reference_resolve(IDirectXFileDataReference *iface, IDirectXFileData **out)
{
	const reference *const self = (reference *)iface;
	if (!out)
		return DXFILEERR_BADVALUE;
	*out = NULL;
	x_object *const own = self->own->target ? self->own->target : x_find(&self->file->top, self->own->name, self->own->has_id ? &self->own->id : NULL);
	return own ? create_data(self->file, own, out) : DXFILEERR_NOTFOUND;
}

static HRESULT create_reference(x_file *file, x_object *own, IDirectXFileObject **out)
{
	static IDirectXFileDataReferenceVtbl methods = {reference_query, reference_add, reference_release, reference_name, reference_id, reference_resolve};
	reference *const self = ALLOC(sizeof *self);
	if (!self)
		return DXFILEERR_BADALLOC;
	*self = (reference){{&methods}, 1, file, own};
	x_add(file);
	InterlockedIncrement(&objects);
	*out = (IDirectXFileObject *)&self->IDirectXFileDataReference_iface;
	return DXFILE_OK;
}

/* ---- an object ---- */

static void data_free(data_object *self)
{
	x_release(self->file);
	FREE(self);
}

COUNTED(data_object, data, IDirectXFileData, &IID_IDirectXFileObject, &IID_IDirectXFileData)

static HRESULT WINAPI data_name(IDirectXFileData *iface, char *out, DWORD *size)
{
	return give_name(((data_object *)iface)->own, out, size);
}

static HRESULT WINAPI data_id(IDirectXFileData *iface, GUID *out)
{
	return give_id(((data_object *)iface)->own, out);
}

/* All of the values, or those of one member. */
static HRESULT WINAPI data_get(IDirectXFileData *iface, const char *member, DWORD *size, void **out)
{
	const x_object *const own = ((data_object *)iface)->own;
	size_t start = 0, length = own->size;
	if (!size || !out)
		return DXFILEERR_BADVALUE;
	if (member && !x_member_place(own->of, own->data, own->size, member, &start, &length))
		return DXFILEERR_BADDATAREFERENCE;
	*size = (DWORD)length;
	*out = own->data + start;
	return DXFILE_OK;
}

static HRESULT WINAPI data_type(IDirectXFileData *iface, const GUID **out)
{
	if (!out)
		return DXFILEERR_BADVALUE;
	*out = &((data_object *)iface)->own->of->id;
	return DXFILE_OK;
}

static HRESULT WINAPI data_next(IDirectXFileData *iface, IDirectXFileObject **out)
{
	data_object *const self = (data_object *)iface;
	if (!out)
		return DXFILEERR_BADVALUE;
	*out = NULL;
	if (self->next >= self->own->count)
		return DXFILEERR_NOMOREOBJECTS;
	x_object *const own = self->own->children[self->next++];
	return own->is_reference ? create_reference(self->file, own, out) : create_data(self->file, own, (IDirectXFileData **)out);
}

x_result copy_object(x_file *to, const x_object *from, x_object **out)
{
	const GUID *const id = from->has_id ? &from->id : NULL;
	if (from->is_reference)
		return x_make_reference(to, from->name, id, out);
	const x_template *const of = x_template_by_id(to, &from->of->id);
	if (!of)
		return X_NO_TEMPLATE;
	x_result result = x_make(to, of, from->name, id, from->data, from->size, out);
	for (UINT index = 0; result == X_FINE && index < from->count; ++index) {
		x_object *child;
		result = copy_object(to, from->children[index], &child);
		if (result == X_FINE)
			result = x_add_child(to, *out, child);
	}
	return result;
}

static HRESULT WINAPI data_add_object(IDirectXFileData *iface, IDirectXFileData *given)
{
	const data_object *const self = (data_object *)iface, *const other = (data_object *)given;
	if (!given)
		return DXFILEERR_BADVALUE;
	x_object *child = other->own;
	x_result result = other->file == self->file ? X_FINE : copy_object(self->file, other->own, &child);
	if (result == X_FINE)
		result = x_add_child(self->file, self->own, child);
	return code_of(result);
}

static HRESULT WINAPI data_add_reference(IDirectXFileData *iface, const char *name, const GUID *id)
{
	const data_object *const self = (data_object *)iface;
	x_object *child;
	if (!name && !id)
		return DXFILEERR_BADVALUE;
	x_result result = x_make_reference(self->file, name, id, &child);
	if (result == X_FINE)
		result = x_add_child(self->file, self->own, child);
	return code_of(result);
}

/* Bytes of a kind of their own beside the values, which the files here cannot hold. */
static HRESULT WINAPI data_add_binary(IDirectXFileData *iface, const char *name, const GUID *id, const char *mime, void *data, DWORD size)
{
	return E_NOTIMPL;
}

HRESULT create_data(x_file *file, x_object *own, IDirectXFileData **out)
{
	static IDirectXFileDataVtbl methods = {data_query, data_add, data_release, data_name, data_id, data_get, data_type, data_next, data_add_object,
		data_add_reference, data_add_binary};
	data_object *const self = ALLOC(sizeof *self);
	if (!self)
		return DXFILEERR_BADALLOC;
	*self = (data_object){{&methods}, 1, file, own, 0};
	x_add(file);
	InterlockedIncrement(&objects);
	*out = &self->IDirectXFileData_iface;
	return DXFILE_OK;
}

/* ---- the objects of a file ---- */

typedef struct {
	IDirectXFileEnumObject IDirectXFileEnumObject_iface;
	LONG references;
	x_file *file;
	UINT next;
	BOOL told;                  /* of what stopped the reading */
} enum_object;

static void enum_free(enum_object *self)
{
	x_release(self->file);
	FREE(self);
}

COUNTED(enum_object, enum, IDirectXFileEnumObject, &IID_IDirectXFileEnumObject)

/* A mistake in the file is told where the objects before it end, once. */
static HRESULT WINAPI enum_next(IDirectXFileEnumObject *iface, IDirectXFileData **out)
{
	enum_object *const self = (enum_object *)iface;
	if (!out)
		return DXFILEERR_BADVALUE;
	*out = NULL;
	if (self->next < self->file->top.count)
		return create_data(self->file, self->file->top.children[self->next++], out);
	if (self->told || self->file->failure == X_FINE || self->file->failure == X_BAD_REFERENCE)
		return DXFILEERR_NOMOREOBJECTS;
	self->told = TRUE;
	return code_of(self->file->failure);
}

static HRESULT find(enum_object *self, const char *name, const GUID *id, IDirectXFileData **out)
{
	if (!out || (!name && !id))
		return DXFILEERR_BADVALUE;
	*out = NULL;
	x_object *const own = x_find(&self->file->top, name, id);
	return own ? create_data(self->file, own, out) : DXFILEERR_NOTFOUND;
}

static HRESULT WINAPI enum_by_id(IDirectXFileEnumObject *iface, REFGUID id, IDirectXFileData **out)
{
	return find((enum_object *)iface, NULL, id, out);
}

static HRESULT WINAPI enum_by_name(IDirectXFileEnumObject *iface, const char *name, IDirectXFileData **out)
{
	return find((enum_object *)iface, name, NULL, out);
}

HRESULT create_enum(x_file *file, IDirectXFileEnumObject **out)
{
	static IDirectXFileEnumObjectVtbl methods = {enum_query, enum_add, enum_release, enum_next, enum_by_id, enum_by_name};
	enum_object *const self = ALLOC(sizeof *self);
	if (!self)
		return DXFILEERR_BADALLOC;
	*self = (enum_object){{&methods}, 1, file};
	x_add(file);
	InterlockedIncrement(&objects);
	*out = &self->IDirectXFileEnumObject_iface;
	return DXFILE_OK;
}
