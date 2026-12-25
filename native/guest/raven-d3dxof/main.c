/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Opening and creating files, and the templates, which are the same for every file object of a program. */
#include <initguid.h>

#include "d3dxof.h"

LONG objects;
static x_file *known;           /* every template the program registered or read */
static SRWLOCK lock = SRWLOCK_INIT;

HRESULT code_of(x_result result)
{
	static const HRESULT codes[] = {DXFILE_OK, DXFILEERR_BADOBJECT, DXFILEERR_BADVALUE, DXFILEERR_BADTYPE, DXFILEERR_NOTFOUND, DXFILEERR_BADFILETYPE,
		DXFILEERR_BADFILEVERSION, DXFILEERR_BADFILEFLOATSIZE, DXFILEERR_PARSEERROR, DXFILEERR_PARSEERROR, DXFILEERR_PARSEERROR, DXFILEERR_BADARRAYSIZE,
		DXFILEERR_BADDATAREFERENCE, DXFILEERR_BADALLOC};
	return codes[result];
}

HRESULT find_interface(void *self, REFIID riid, void **out, const IID *const *ids, UINT count)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (UINT index = 0; index < count; ++index)
		if (IsEqualIID(riid, ids[index])) {
			((IUnknown *)self)->lpVtbl->AddRef(self);
			*out = self;
			return S_OK;
		}
	return E_NOINTERFACE;
}

/* A file that knows the templates there are so far. */
static x_file *create_file(void)
{
	x_file *const own = x_create();
	AcquireSRWLockShared(&lock);
	const x_result result = own && known ? x_copy_templates(own, known) : X_FINE;
	ReleaseSRWLockShared(&lock);
	if (result == X_FINE)
		return own;
	x_release(own);
	return NULL;
}

static x_result remember_templates(const x_file *from)
{
	AcquireSRWLockExclusive(&lock);
	if (!known)
		known = x_create();
	const x_result result = known ? x_copy_templates(known, from) : X_NO_MEMORY;
	ReleaseSRWLockExclusive(&lock);
	return result;
}

typedef struct {
	IDirectXFile IDirectXFile_iface;
	LONG references;
} file_object;

static void file_free(file_object *self)
{
	FREE(self);
}

COUNTED(file_object, file, IDirectXFile, &IID_IDirectXFile)

static HRESULT read_all(const char *path, void **data, SIZE_T *size)
{
	const HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	LARGE_INTEGER whole;
	DWORD done;
	*data = NULL;
	if (file == INVALID_HANDLE_VALUE)
		return DXFILEERR_FILENOTFOUND;
	HRESULT result = GetFileSizeEx(file, &whole) && whole.QuadPart < 0x7fffffff ? DXFILE_OK : DXFILEERR_BADFILE;
	if (SUCCEEDED(result) && !(*data = ALLOC((SIZE_T)whole.QuadPart + 1)))
		result = DXFILEERR_BADALLOC;
	if (SUCCEEDED(result) && (!ReadFile(file, *data, (DWORD)whole.QuadPart, &done, NULL) || done != whole.QuadPart))
		result = DXFILEERR_BADFILE;
	*size = (SIZE_T)whole.QuadPart;
	CloseHandle(file);
	return result;
}
