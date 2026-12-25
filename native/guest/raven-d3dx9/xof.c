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
