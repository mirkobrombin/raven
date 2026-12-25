/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Files of objects that templates describe, as programs see them. */
#include "xof.h"

#include "../raven-xfile/xfile.h"

static HRESULT code_of(x_result result)
{
	static const HRESULT codes[] = {S_OK, D3DXFERR_BADOBJECT, D3DXFERR_BADVALUE, D3DXFERR_BADTYPE, D3DXFERR_NOTFOUND, D3DXFERR_BADFILETYPE,
		D3DXFERR_BADFILEVERSION, D3DXFERR_BADFILEFLOATSIZE, D3DXFERR_BADFILE, D3DXFERR_PARSEERROR, D3DXFERR_BADOBJECT, D3DXFERR_BADARRAYSIZE,
		D3DXFERR_BADDATAREFERENCE, E_OUTOFMEMORY};
	return codes[result];
}

/* What the room for a name has to be goes out too; without room for it only that. */
static HRESULT give_name(const char *name, char *out, SIZE_T *size)
{
	const SIZE_T wanted = name && *name ? strlen(name) + 1 : 0;
	if (!size)
		return D3DXFERR_BADVALUE;
	if (out && wanted > *size)
		return D3DXFERR_BADVALUE;
	if (out && (wanted || *size))
		memcpy(out, wanted ? name : "", MAX(wanted, 1));
	*size = wanted;
	return S_OK;
}

typedef struct {
	ID3DXFile ID3DXFile_iface;
	LONG references;
	x_file *file;
} file_object;

typedef struct {
	ID3DXFileEnumObject ID3DXFileEnumObject_iface;
	LONG references;
	x_file *file;
	ID3DXFile *owner;
} enum_object;

/* An object that a reference leads to: `via` is the reference, or the object itself. */
typedef struct {
	ID3DXFileData ID3DXFileData_iface;
	LONG references;
	x_object *via, *own;
	ID3DXFileEnumObject *owner;
} data_object;

typedef struct {
	ID3DXFileSaveObject ID3DXFileSaveObject_iface;
	LONG references;
	x_file *file;
	ID3DXFile *owner;
	WCHAR *path;
	D3DXF_FILEFORMAT format;
} save_object;

typedef struct {
	ID3DXFileSaveData ID3DXFileSaveData_iface;
	LONG references;
	x_object *own;
	save_object *owner;
} save_data;

/* ---- one object ---- */

static HRESULT create_data(ID3DXFileEnumObject *owner, x_object *via, ID3DXFileData **out);

static void data_free(data_object *self)
{
	self->owner->lpVtbl->Release(self->owner);
	FREE(self);
}

COUNTED(data_object, data, ID3DXFileData)

static HRESULT WINAPI data_enum(ID3DXFileData *iface, ID3DXFileEnumObject **out)
{
	if (!out)
		return E_POINTER;
	*out = ((data_object *)iface)->owner;
	(*out)->lpVtbl->AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI data_name(ID3DXFileData *iface, char *name, SIZE_T *size)
{
	return give_name(((data_object *)iface)->own->name, name, size);
}

static HRESULT WINAPI data_id(ID3DXFileData *iface, GUID *out)
{
	const x_object *const own = ((data_object *)iface)->own;
	if (!out)
		return E_POINTER;
	*out = own->has_id ? own->id : GUID_NULL;
	return S_OK;
}

static HRESULT WINAPI data_lock(ID3DXFileData *iface, SIZE_T *size, const void **out)
{
	const x_object *const own = ((data_object *)iface)->own;
	if (!size || !out)
		return E_POINTER;
	*size = own->size;
	*out = own->data;
	return S_OK;
}

static HRESULT WINAPI data_unlock(ID3DXFileData *iface)
{
	(void)iface;
	return S_OK;
}

static HRESULT WINAPI data_type(ID3DXFileData *iface, GUID *out)
{
	if (!out)
		return E_POINTER;
	*out = ((data_object *)iface)->own->of->id;
	return S_OK;
}

static BOOL WINAPI data_is_reference(ID3DXFileData *iface)
{
	return ((data_object *)iface)->via->is_reference;
}

static HRESULT WINAPI data_children(ID3DXFileData *iface, SIZE_T *out)
{
	if (!out)
		return E_POINTER;
	*out = ((data_object *)iface)->own->count;
	return S_OK;
}

static HRESULT WINAPI data_child(ID3DXFileData *iface, SIZE_T index, ID3DXFileData **out)
{
	const data_object *const self = (data_object *)iface;
	if (!out)
		return E_POINTER;
	*out = NULL;
	return index < self->own->count ? create_data(self->owner, self->own->children[index], out) : D3DXFERR_NOMOREOBJECTS;
}

static HRESULT create_data(ID3DXFileEnumObject *owner, x_object *via, ID3DXFileData **out)
{
	static ID3DXFileDataVtbl methods = {data_query, data_add, data_release, data_enum, data_name, data_id, data_lock, data_unlock, data_type,
		data_is_reference, data_children, data_child};
	if (!x_actual(via))
		return D3DXFERR_BADDATAREFERENCE;
	data_object *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	*self = (data_object){{&methods}, 1, via, x_actual(via), owner};
	owner->lpVtbl->AddRef(owner);
	*out = &self->ID3DXFileData_iface;
	return S_OK;
}

/* ---- the objects of a file ---- */

static void enum_free(enum_object *self)
{
	x_release(self->file);
	self->owner->lpVtbl->Release(self->owner);
	FREE(self);
}

COUNTED(enum_object, enum, ID3DXFileEnumObject)

static HRESULT WINAPI enum_file(ID3DXFileEnumObject *iface, ID3DXFile **out)
{
	if (!out)
		return E_POINTER;
	*out = ((enum_object *)iface)->owner;
	(*out)->lpVtbl->AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI enum_children(ID3DXFileEnumObject *iface, SIZE_T *out)
{
	if (!out)
		return E_POINTER;
	*out = ((enum_object *)iface)->file->top.count;
	return S_OK;
}

static HRESULT WINAPI enum_child(ID3DXFileEnumObject *iface, SIZE_T index, ID3DXFileData **out)
{
	const x_object *const top = &((enum_object *)iface)->file->top;
	if (!out)
		return E_POINTER;
	*out = NULL;
	return index < top->count ? create_data(iface, top->children[index], out) : D3DXFERR_NOMOREOBJECTS;
}

static HRESULT find(ID3DXFileEnumObject *iface, const char *name, const GUID *id, ID3DXFileData **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	x_object *const own = x_find(&((enum_object *)iface)->file->top, name, id);
	return own ? create_data(iface, own, out) : D3DXFERR_NOTFOUND;
}

static HRESULT WINAPI enum_by_id(ID3DXFileEnumObject *iface, REFGUID id, ID3DXFileData **out)
{
	return find(iface, NULL, id, out);
}

static HRESULT WINAPI enum_by_name(ID3DXFileEnumObject *iface, const char *name, ID3DXFileData **out)
{
	return name ? find(iface, name, NULL, out) : E_POINTER;
}

/* ---- a file to write ---- */

static HRESULT create_save_data(save_object *owner, x_object *own, ID3DXFileSaveData **out);

static void save_free(save_object *self)
{
	x_release(self->file);
	self->owner->lpVtbl->Release(self->owner);
	FREE(self->path);
	FREE(self);
}

COUNTED(save_object, save, ID3DXFileSaveObject)

static HRESULT WINAPI save_file(ID3DXFileSaveObject *iface, ID3DXFile **out)
{
	if (!out)
		return E_POINTER;
	*out = ((save_object *)iface)->owner;
	(*out)->lpVtbl->AddRef(*out);
	return S_OK;
}

/* A new object for `parent`, or for the file. */
static HRESULT make_object(save_object *self, x_object *parent, const GUID *kind, const char *name, const GUID *id, SIZE_T size, const void *data,
	ID3DXFileSaveData **out)
{
	x_object *made;
	if (!kind)
		return D3DXFERR_BADVALUE;
	const x_template *const of = x_template_by_id(self->file, kind);
	if (!of)
		return D3DXFERR_BADOBJECT;
	x_result result = x_make(self->file, of, name, id, data, size, &made);
	if (result == X_FINE)
		result = x_add_child(self->file, parent, made);
	return result != X_FINE ? code_of(result) : out ? create_save_data(self, made, out) : S_OK;
}

static HRESULT WINAPI save_add_object(ID3DXFileSaveObject *iface, REFGUID kind, const char *name, const GUID *id, SIZE_T size, const void *data,
	ID3DXFileSaveData **out)
{
	save_object *const self = (save_object *)iface;
	return make_object(self, &self->file->top, kind, name, id, size, data, out);
}

static HRESULT WINAPI save_save(ID3DXFileSaveObject *iface)
{
	const save_object *const self = (save_object *)iface;
	const x_template **const templates = ALLOC(MAX(self->file->template_count, 1) * sizeof *templates);
	UINT count = 0;
	size_t size;
	DWORD written;
	if (!templates)
		return E_OUTOFMEMORY;
	for (UINT index = 0; index < self->file->top.count; ++index)
		x_list_templates(self->file->top.children[index], templates, &count, self->file->template_count);
	BYTE *const data = x_write(templates, count, self->file->top.children, self->file->top.count, self->format, &size);
	FREE(templates);
	if (!data)
		return E_OUTOFMEMORY;
	const HANDLE file = CreateFileW(self->path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	const BOOL fine = file != INVALID_HANDLE_VALUE && WriteFile(file, data, (DWORD)size, &written, NULL) && written == size;
	if (file != INVALID_HANDLE_VALUE)
		CloseHandle(file);
	FREE(data);
	return fine ? S_OK : D3DXFERR_BADFILE;
}

static void save_data_free(save_data *self)
{
	save_release(&self->owner->ID3DXFileSaveObject_iface);
	FREE(self);
}

COUNTED(save_data, save_data, ID3DXFileSaveData)

static HRESULT WINAPI save_data_save(ID3DXFileSaveData *iface, ID3DXFileSaveObject **out)
{
	if (!out)
		return E_POINTER;
	*out = &((save_data *)iface)->owner->ID3DXFileSaveObject_iface;
	save_add(*out);
	return S_OK;
}

static HRESULT WINAPI save_data_name(ID3DXFileSaveData *iface, char *name, SIZE_T *size)
{
	return give_name(((save_data *)iface)->own->name, name, size);
}

static HRESULT WINAPI save_data_id(ID3DXFileSaveData *iface, GUID *out)
{
	const x_object *const own = ((save_data *)iface)->own;
	if (!out)
		return E_POINTER;
	*out = own->has_id ? own->id : GUID_NULL;
	return S_OK;
}

static HRESULT WINAPI save_data_type(ID3DXFileSaveData *iface, GUID *out)
{
	if (!out)
		return E_POINTER;
	*out = ((save_data *)iface)->own->of->id;
	return S_OK;
}

static HRESULT WINAPI save_data_add_object(ID3DXFileSaveData *iface, REFGUID kind, const char *name, const GUID *id, SIZE_T size, const void *data,
	ID3DXFileSaveData **out)
{
	const save_data *const self = (save_data *)iface;
	return make_object(self->owner, self->own, kind, name, id, size, data, out);
}

static HRESULT WINAPI save_data_add_reference(ID3DXFileSaveData *iface, const char *name, const GUID *id)
{
	const save_data *const self = (save_data *)iface;
	x_object *made;
	if (!name && !id)
		return D3DXFERR_BADVALUE;
	x_result result = x_make_reference(self->owner->file, name, id, &made);
	if (result == X_FINE)
		result = x_add_child(self->owner->file, self->own, made);
	return code_of(result);
}

static HRESULT create_save_data(save_object *owner, x_object *own, ID3DXFileSaveData **out)
{
	static ID3DXFileSaveDataVtbl methods = {save_data_query, save_data_add, save_data_release, save_data_save, save_data_name, save_data_id,
		save_data_type, save_data_add_object, save_data_add_reference};
	save_data *const self = ALLOC(sizeof *self);
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	*self = (save_data){{&methods}, 1, own, owner};
	save_add(&owner->ID3DXFileSaveObject_iface);
	*out = &self->ID3DXFileSaveData_iface;
	return S_OK;
}

/* ---- the file object ---- */

static void file_free(file_object *self)
{
	x_release(self->file);
	FREE(self);
}

COUNTED(file_object, file, ID3DXFile)

static HRESULT WINAPI file_enum(ID3DXFile *iface, const void *source, D3DXF_FILELOADOPTIONS kind, ID3DXFileEnumObject **out)
{
	static ID3DXFileEnumObjectVtbl methods = {enum_query, enum_add, enum_release, enum_file, enum_children, enum_child, enum_by_id, enum_by_name};
	const void *data = NULL;
	void *held = NULL;
	SIZE_T size = 0;
	DWORD small = 0;
	HRESULT result = S_OK;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!source)
		return D3DXFERR_BADVALUE;
	if (kind == D3DXF_FILELOAD_FROMFILE || kind == D3DXF_FILELOAD_FROMWFILE) {
		WCHAR *const made = kind == D3DXF_FILELOAD_FROMFILE ? wide_text(source) : NULL;
		result = kind == D3DXF_FILELOAD_FROMFILE && !made ? E_OUTOFMEMORY : FAILED(read_file(made ? made : source, &held, &small)) ? D3DXFERR_FILENOTFOUND : S_OK;
		data = held;
		size = small;
		FREE(made);
	} else if (kind == D3DXF_FILELOAD_FROMRESOURCE) {
		const D3DXF_FILELOADRESOURCE *const from = source;
		const HRSRC place = FindResourceA(from->hModule, from->lpName, from->lpType);
		const HGLOBAL loaded = place ? LoadResource(from->hModule, place) : NULL;
		data = loaded ? LockResource(loaded) : NULL;
		size = data ? SizeofResource(from->hModule, place) : 0;
		result = data ? S_OK : D3DXFERR_RESOURCENOTFOUND;
	} else if (kind == D3DXF_FILELOAD_FROMMEMORY) {
		const D3DXF_FILELOADMEMORY *const from = source;
		data = from->lpMemory;
		size = from->dSize;
		result = data ? S_OK : D3DXFERR_BADVALUE;
	} else {
		return D3DXFERR_BADVALUE;
	}
	if (FAILED(result))
		return result;
	enum_object *const self = ALLOC(sizeof *self);
	x_file *const file = x_create();
	x_result read = self && file ? x_copy_templates(file, ((file_object *)iface)->file) : X_NO_MEMORY;
	if (read == X_FINE)
		read = x_read(file, data, size, TRUE);
	FREE(held);
	/* What a reference leads to is found when the program goes there. */
	if (read != X_FINE && read != X_BAD_REFERENCE) {
		x_release(file);
		FREE(self);
		return code_of(read);
	}
	*self = (enum_object){{&methods}, 1, file, iface};
	file_add(iface);
	*out = &self->ID3DXFileEnumObject_iface;
	return S_OK;
}

static HRESULT WINAPI file_save(ID3DXFile *iface, const void *target, D3DXF_FILESAVEOPTIONS kind, D3DXF_FILEFORMAT format, ID3DXFileSaveObject **out)
{
	static ID3DXFileSaveObjectVtbl methods = {save_query, save_add, save_release, save_file, save_add_object, save_save};
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!target || kind > D3DXF_FILESAVE_TOWFILE || format > (D3DXF_FILEFORMAT_TEXT | D3DXF_FILEFORMAT_COMPRESSED))
		return D3DXFERR_BADVALUE;
	save_object *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	*self = (save_object){{&methods}, 1, x_create(), iface, NULL, format};
	file_add(iface);
	if (kind == D3DXF_FILESAVE_TOFILE)
		self->path = wide_text(target);
	else if ((self->path = ALLOC((wcslen(target) + 1) * sizeof(WCHAR))))
		wcscpy(self->path, target);
	const x_result result = self->file && self->path ? x_copy_templates(self->file, ((file_object *)iface)->file) : X_NO_MEMORY;
	if (result != X_FINE) {
		save_release(&self->ID3DXFileSaveObject_iface);
		return code_of(result);
	}
	*out = &self->ID3DXFileSaveObject_iface;
	return S_OK;
}

static HRESULT WINAPI file_register(ID3DXFile *iface, const void *data, SIZE_T size)
{
	return data && size ? code_of(x_read(((file_object *)iface)->file, data, size, FALSE)) : D3DXFERR_BADVALUE;
}

static HRESULT WINAPI file_register_enum(ID3DXFile *iface, ID3DXFileEnumObject *from)
{
	return from ? code_of(x_copy_templates(((file_object *)iface)->file, ((enum_object *)from)->file)) : D3DXFERR_BADVALUE;
}

HRESULT WINAPI D3DXFileCreate(ID3DXFile **out)
{
	static ID3DXFileVtbl methods = {file_query, file_add, file_release, file_enum, file_save, file_register, file_register_enum};
	if (!out)
		return E_POINTER;
	*out = NULL;
	file_object *const self = ALLOC(sizeof *self);
	if (!self || !(self->file = x_create())) {
		FREE(self);
		return E_OUTOFMEMORY;
	}
	self->ID3DXFile_iface.lpVtbl = &methods;
	self->references = 1;
	*out = &self->ID3DXFile_iface;
	return S_OK;
}
