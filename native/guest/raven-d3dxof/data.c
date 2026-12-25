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
