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

static HRESULT WINAPI file_enum(IDirectXFile *iface, void *source, DXFILELOADOPTIONS kind, IDirectXFileEnumObject **out)
{
	const void *data = NULL;
	void *held = NULL;
	SIZE_T size = 0;
	HRESULT result = DXFILE_OK;
	if (!out)
		return DXFILEERR_BADVALUE;
	*out = NULL;
	if (!source)
		return DXFILEERR_BADVALUE;
	if (kind == DXFILELOAD_FROMRESOURCE) {
		const DXFILELOADRESOURCE *const from = source;
		const HRSRC place = FindResourceA(from->hModule, from->lpName, from->lpType);
		const HGLOBAL loaded = place ? LoadResource(from->hModule, place) : NULL;
		data = loaded ? LockResource(loaded) : NULL;
		size = data ? SizeofResource(from->hModule, place) : 0;
		result = data ? DXFILE_OK : DXFILEERR_RESOURCENOTFOUND;
	} else if (kind == DXFILELOAD_FROMMEMORY) {
		const DXFILELOADMEMORY *const from = source;
		data = from->lpMemory;
		size = from->dSize;
		result = data ? DXFILE_OK : DXFILEERR_BADVALUE;
	} else if (kind == DXFILELOAD_FROMFILE) {
		result = read_all(source, &held, &size);
		data = held;
	} else {
		result = DXFILEERR_FILENOTFOUND;
	}
	x_file *const file = SUCCEEDED(result) ? create_file() : NULL;
	if (SUCCEEDED(result) && !file)
		result = DXFILEERR_BADALLOC;
	if (SUCCEEDED(result)) {
		file->forgiving = TRUE;
		const x_result read = x_read(file, data, size, TRUE);
		if (read == X_BAD_FILE_TYPE || read == X_BAD_VERSION || read == X_BAD_FLOAT_SIZE || read == X_NO_MEMORY)
			result = code_of(read);
		else
			remember_templates(file);
	}
	if (SUCCEEDED(result))
		result = create_enum(file, out);
	if (file)
		x_release(file);
	FREE(held);
	return result;
}

static HRESULT WINAPI file_save(IDirectXFile *iface, const char *path, DXFILEFORMAT format, IDirectXFileSaveObject **out)
{
	if (!out)
		return DXFILEERR_BADVALUE;
	*out = NULL;
	if (!path || format > (DXFILEFORMAT_TEXT | DXFILEFORMAT_COMPRESSED))
		return DXFILEERR_BADVALUE;
	x_file *const file = create_file();
	if (!file)
		return DXFILEERR_BADALLOC;
	const HANDLE target = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	const HRESULT result = target == INVALID_HANDLE_VALUE ? DXFILEERR_BADFILE : create_save(file, target, format, out);
	if (FAILED(result) && target != INVALID_HANDLE_VALUE)
		CloseHandle(target);
	x_release(file);
	return result;
}

static HRESULT WINAPI file_register(IDirectXFile *iface, void *data, DWORD size)
{
	if (!data)
		return DXFILEERR_BADVALUE;
	x_file *const file = create_file();
	if (!file)
		return DXFILEERR_BADALLOC;
	x_result result = x_read(file, data, size, FALSE);
	if (result == X_FINE)
		result = remember_templates(file);
	x_release(file);
	return code_of(result);
}

HRESULT WINAPI DirectXFileCreate(IDirectXFile **out)
{
	static IDirectXFileVtbl methods = {file_query, file_add, file_release, file_enum, file_save, file_register};
	if (!out)
		return DXFILEERR_BADVALUE;
	*out = NULL;
	file_object *const self = ALLOC(sizeof *self);
	if (!self)
		return DXFILEERR_BADALLOC;
	*self = (file_object){{&methods}, 1};
	InterlockedIncrement(&objects);
	*out = &self->IDirectXFile_iface;
	return DXFILE_OK;
}

/* ---- the class ---- */

static HRESULT WINAPI factory_query(IClassFactory *iface, REFIID riid, void **out)
{
	static const IID *const ids[] = {&IID_IUnknown, &IID_IClassFactory};
	return find_interface(iface, riid, out, ids, COUNT(ids));
}

static ULONG WINAPI factory_add(IClassFactory *iface) { return 2; }
static ULONG WINAPI factory_release(IClassFactory *iface) { return 1; }

static HRESULT WINAPI factory_create(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
	IDirectXFile *made;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	HRESULT result = DirectXFileCreate(&made);
	if (FAILED(result))
		return result;
	result = made->lpVtbl->QueryInterface(made, riid, out);
	made->lpVtbl->Release(made);
	return result;
}

static HRESULT WINAPI factory_lock(IClassFactory *iface, BOOL locked)
{
	if (locked)
		InterlockedIncrement(&objects);
	else
		InterlockedDecrement(&objects);
	return S_OK;
}

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out)
{
	static IClassFactoryVtbl methods = {factory_query, factory_add, factory_release, factory_create, factory_lock};
	static IClassFactory factory = {&methods};
	if (!out)
		return E_POINTER;
	*out = NULL;
	return IsEqualCLSID(clsid, &CLSID_CDirectXFile) ? factory_query(&factory, riid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }

HRESULT WINAPI DllRegisterServer(void) { return S_OK; }

HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	else if (reason == DLL_PROCESS_DETACH && !reserved && known)
		x_release(known);
	return TRUE;
}
