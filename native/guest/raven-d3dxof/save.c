/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A file being written: its templates and objects are gathered, and go to it when the program lets it go. */
#include "d3dxof.h"

typedef struct {
	IDirectXFileSaveObject IDirectXFileSaveObject_iface;
	LONG references;
	x_file *file;
	HANDLE target;
	DXFILEFORMAT format;
	const x_template **templates;
	UINT template_count, saved_count, saved_room;
	x_object **saved;
} save_object;

static void save_free(save_object *self)
{
	size_t size;
	DWORD done;
	BYTE *const data = x_write(self->templates, self->template_count, self->saved, self->saved_count, self->format, &size);
	if (data)
		WriteFile(self->target, data, (DWORD)size, &done, NULL);
	FREE(data);
	CloseHandle(self->target);
	FREE(self->templates);
	FREE(self->saved);
	x_release(self->file);
	FREE(self);
}

COUNTED(save_object, save, IDirectXFileSaveObject, &IID_IDirectXFileSaveObject)

static HRESULT WINAPI save_templates(IDirectXFileSaveObject *iface, DWORD count, const GUID **ids)
{
	save_object *const self = (save_object *)iface;
	if (count && !ids)
		return DXFILEERR_BADVALUE;
	const x_template **const list = ALLOC((self->template_count + (size_t)count + 1) * sizeof *list);
	UINT whole = self->template_count;
	HRESULT result = list ? DXFILE_OK : DXFILEERR_BADALLOC;
	if (list && whole)
		memcpy(list, self->templates, whole * sizeof *list);
	for (DWORD index = 0; SUCCEEDED(result) && index < count; ++index)
		if (!ids[index] || !(list[whole++] = x_template_by_id(self->file, ids[index])))
			result = E_FAIL;
	if (FAILED(result)) {
		FREE(list);
		return result;
	}
	FREE(self->templates);
	self->templates = list;
	self->template_count = whole;
	return DXFILE_OK;
}

static HRESULT WINAPI save_create(IDirectXFileSaveObject *iface, REFGUID kind, const char *name, const GUID *id, DWORD size, void *data, IDirectXFileData **out)
{
	const save_object *const self = (save_object *)iface;
	x_object *made;
	if (!out)
		return DXFILEERR_BADVALUE;
	*out = NULL;
	const x_template *const of = kind ? x_template_by_id(self->file, kind) : NULL;
	if (!of || (size && !data))
		return DXFILEERR_BADVALUE;
	/* Programs may give more bytes than the values take. */
	const x_result result = x_make(self->file, of, name, id, data, x_template_size(of, data, size), &made);
	return result == X_FINE ? create_data(self->file, made, out) : code_of(result);
}

static HRESULT WINAPI save_data(IDirectXFileSaveObject *iface, IDirectXFileData *given)
{
	save_object *const self = (save_object *)iface;
	const data_object *const data = (data_object *)given;
	if (!given)
		return DXFILEERR_BADVALUE;
	x_object *own = data->own;
	const x_result result = data->file == self->file ? X_FINE : copy_object(self->file, data->own, &own);
	if (result != X_FINE)
		return code_of(result);
	if (self->saved_count == self->saved_room) {
		const UINT room = self->saved_room ? self->saved_room * 2 : 16;
		x_object **const more = ALLOC(room * sizeof *more);
		if (!more)
			return DXFILEERR_BADALLOC;
		if (self->saved_count)
			memcpy(more, self->saved, self->saved_count * sizeof *more);
		FREE(self->saved);
		self->saved = more;
		self->saved_room = room;
	}
	self->saved[self->saved_count++] = own;
	return DXFILE_OK;
}

HRESULT create_save(x_file *file, HANDLE target, DXFILEFORMAT format, IDirectXFileSaveObject **out)
{
	static IDirectXFileSaveObjectVtbl methods = {save_query, save_add, save_release, save_templates, save_create, save_data};
	save_object *const self = ALLOC(sizeof *self);
	if (!self)
		return DXFILEERR_BADALLOC;
	*self = (save_object){{&methods}, 1, file, target, format};
	x_add(file);
	InterlockedIncrement(&objects);
	*out = &self->IDirectXFileSaveObject_iface;
	return DXFILE_OK;
}
