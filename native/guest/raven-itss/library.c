/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven itss component: ITStorage, the object programs open compiled help files with. */
#include "chm.h"

typedef struct library_face library_face;

/* What of the compression a program may set for the files it writes. */
typedef struct {
	UINT count, values[1];
} control_data;

typedef struct {
	HRESULT (WINAPI *QueryInterface)(library_face *face, REFIID riid, void **out);
	ULONG (WINAPI *AddRef)(library_face *face);
	ULONG (WINAPI *Release)(library_face *face);
	HRESULT (WINAPI *StgCreateDocfile)(library_face *face, const WCHAR *name, DWORD mode, DWORD reserved, IStorage **out);
	HRESULT (WINAPI *StgCreateDocfileOnILockBytes)(library_face *face, ILockBytes *bytes, DWORD mode, DWORD reserved, IStorage **out);
	HRESULT (WINAPI *StgIsStorageFile)(library_face *face, const WCHAR *name);
	HRESULT (WINAPI *StgIsStorageILockBytes)(library_face *face, ILockBytes *bytes);
	HRESULT (WINAPI *StgOpenStorage)(library_face *face, const WCHAR *name, IStorage *priority, DWORD mode, SNB exclude, DWORD reserved, IStorage **out);
	HRESULT (WINAPI *StgOpenStorageOnILockBytes)(library_face *face, ILockBytes *bytes, IStorage *priority, DWORD mode, SNB exclude, DWORD reserved,
		IStorage **out);
	HRESULT (WINAPI *StgSetTimes)(library_face *face, const WCHAR *name, const FILETIME *created, const FILETIME *read, const FILETIME *written);
	HRESULT (WINAPI *SetControlData)(library_face *face, control_data *data);
	HRESULT (WINAPI *DefaultControlData)(library_face *face, control_data **data);
	HRESULT (WINAPI *Compact)(library_face *face, const WCHAR *name, int level);
} library_methods;

struct library_face {
	const library_methods *lpVtbl;
};

typedef struct {
	library_face face;
	LONG references;
} library;

static const IID library_iid = {0x88cc31de, 0x27ab, 0x11d0, {0x9d, 0xf9, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xec}};

static HRESULT WINAPI library_QueryInterface(library_face *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualGUID(riid, &IID_IUnknown) && !IsEqualGUID(riid, &library_iid))
		return E_NOINTERFACE;
	*out = face;
	face->lpVtbl->AddRef(face);
	return S_OK;
}

static ULONG WINAPI library_AddRef(library_face *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, library, face)->references); }

static ULONG WINAPI library_Release(library_face *face)
{
	library *const self = CONTAINING_RECORD(face, library, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

/* Help files are written by their compiler; the library here only reads them. */
static HRESULT WINAPI library_StgCreateDocfile(library_face *face, const WCHAR *name, DWORD mode, DWORD reserved, IStorage **out) { return E_NOTIMPL; }

static HRESULT WINAPI library_StgCreateDocfileOnILockBytes(library_face *face, ILockBytes *bytes, DWORD mode, DWORD reserved, IStorage **out)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI library_StgIsStorageFile(library_face *face, const WCHAR *name) { return name && chm_is_one(name, NULL) ? S_OK : S_FALSE; }

static HRESULT WINAPI library_StgIsStorageILockBytes(library_face *face, ILockBytes *bytes) { return bytes && chm_is_one(NULL, bytes) ? S_OK : S_FALSE; }

static HRESULT open_file(const WCHAR *name, ILockBytes *bytes, IStorage **out)
{
	chm *file;
	HRESULT status;
	if (!out || (!name && !bytes))
		return STG_E_INVALIDPOINTER;
	*out = NULL;
	if (SUCCEEDED(status = chm_open(name, bytes, &file))) {
		status = storage_create(file, L"/", out);
		chm_drop(file);
	}
	return status;
}

static HRESULT WINAPI library_StgOpenStorage(library_face *face, const WCHAR *name, IStorage *priority, DWORD mode, SNB exclude, DWORD reserved, IStorage **out)
{
	return open_file(name, NULL, out);
}

static HRESULT WINAPI library_StgOpenStorageOnILockBytes(library_face *face, ILockBytes *bytes, IStorage *priority, DWORD mode, SNB exclude, DWORD reserved,
	IStorage **out)
{
	return open_file(NULL, bytes, out);
}

static HRESULT WINAPI library_StgSetTimes(library_face *face, const WCHAR *name, const FILETIME *created, const FILETIME *read, const FILETIME *written)
{
	const HANDLE file = CreateFileW(name, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	BOOL done;
	if (file == INVALID_HANDLE_VALUE)
		return STG_E_FILENOTFOUND;
	done = SetFileTime(file, created, read, written);
	CloseHandle(file);
	return done ? S_OK : STG_E_ACCESSDENIED;
}

static HRESULT WINAPI library_SetControlData(library_face *face, control_data *data) { return data ? S_OK : E_POINTER; }

static HRESULT WINAPI library_DefaultControlData(library_face *face, control_data **data) { return data ? *data = NULL, E_NOTIMPL : E_POINTER; }

static HRESULT WINAPI library_Compact(library_face *face, const WCHAR *name, int level) { return library_StgIsStorageFile(face, name) == S_OK ? S_OK : STG_E_FILENOTFOUND; }

static const library_methods methods = {library_QueryInterface, library_AddRef, library_Release, library_StgCreateDocfile,
	library_StgCreateDocfileOnILockBytes, library_StgIsStorageFile, library_StgIsStorageILockBytes, library_StgOpenStorage,
	library_StgOpenStorageOnILockBytes, library_StgSetTimes, library_SetControlData, library_DefaultControlData, library_Compact};

HRESULT create_library(IUnknown *outer, REFIID riid, void **out)
{
	library *const self = outer ? NULL : allocate(sizeof *self);
	HRESULT status;
	*out = NULL;
	if (!self)
		return outer ? CLASS_E_NOAGGREGATION : E_OUTOFMEMORY;
	self->face.lpVtbl = &methods;
	self->references = 1;
	InterlockedIncrement(&objects);
	status = library_QueryInterface(&self->face, riid, out);
	library_Release(&self->face);
	return status;
}
