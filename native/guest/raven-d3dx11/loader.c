/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Where the bytes of images and shaders come from: memory, files and resources. */
#include "helper.h"

#if DIRECT3D == 11
#define NO_FILE D3D11_ERROR_FILE_NOT_FOUND
#else
#define NO_FILE D3D10_ERROR_FILE_NOT_FOUND
#endif

typedef struct {
	data_loader loader;
	WCHAR *path;               /* of a file, whose bytes are read when asked for and freed with the loader */
	void *read;
	const void *data;
	SIZE_T size;
} source;

static HRESULT WINAPI source_load(data_loader *iface)
{
	source *const self = (source *)iface;
	LARGE_INTEGER size;
	DWORD done = 0;
	HRESULT result = S_OK;
	if (!self->path || self->read)
		return S_OK;
	const HANDLE file = CreateFileW(self->path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return NO_FILE;
	if (!GetFileSizeEx(file, &size) || size.HighPart || !(self->read = ALLOC((size_t)size.LowPart + 1)))
		result = E_OUTOFMEMORY;
	else if (!ReadFile(file, self->read, size.LowPart, &done, NULL) || done != size.LowPart)
		result = E_FAIL;
	CloseHandle(file);
	self->data = self->read;
	self->size = done;
	return result;
}

static HRESULT WINAPI source_open(data_loader *iface, void **data, SIZE_T *size)
{
	const source *const self = (source *)iface;
	if (!self->data)
		return E_FAIL;
	*data = (void *)self->data;
	*size = self->size;
	return S_OK;
}

static HRESULT WINAPI source_leave(data_loader *iface)
{
	source *const self = (source *)iface;
	FREE(self->path);
	FREE(self->read);
	FREE(self);
	return S_OK;
}

static const data_loader_methods source_methods = {source_load, source_open, source_leave};

static source *new_source(data_loader **out)
{
	source *const self = ALLOC(sizeof *self);
	if (self) {
		self->loader.lpVtbl = &source_methods;
		*out = &self->loader;
	}
	return self;
}

HRESULT WINAPI D3DX(CreateAsyncMemoryLoader)(const void *data, SIZE_T size, data_loader **out)
{
	if (!data || !out)
		return E_FAIL;
	source *const self = new_source(out);
	if (!self)
		return E_OUTOFMEMORY;
	self->data = data;
	self->size = size;
	return S_OK;
}

HRESULT WINAPI D3DX(CreateAsyncFileLoaderW)(const WCHAR *path, data_loader **out)
{
	if (!path || !out)
		return E_FAIL;
	const size_t size = ((size_t)lstrlenW(path) + 1) * sizeof *path;
	WCHAR *const own = ALLOC(size);
	source *const self = own ? new_source(out) : NULL;
	if (!self) {
		FREE(own);
		return E_OUTOFMEMORY;
	}
	memcpy(own, path, size);
	self->path = own;
	return S_OK;
}

HRESULT WINAPI D3DX(CreateAsyncFileLoaderA)(const char *path, data_loader **out)
{
	WCHAR *const wide = path ? wide_text(path) : NULL;
	const HRESULT result = path && !wide ? E_OUTOFMEMORY : D3DX(CreateAsyncFileLoaderW)(wide, out);
	FREE(wide);
	return result;
}

/* Images are kept as raw data, and bitmaps as the system keeps them, without the header of their files. */
static HRESULT load_resource(HMODULE module, HRSRC found, data_loader **out)
{
	const HGLOBAL block = found ? LoadResource(module, found) : NULL;
	const void *const data = block ? LockResource(block) : NULL;
	return data && out ? D3DX(CreateAsyncMemoryLoader)(data, SizeofResource(module, found), out) : D3DXERR_INVALIDDATA;
}

HRESULT WINAPI D3DX(CreateAsyncResourceLoaderA)(HMODULE module, const char *name, data_loader **out)
{
	return load_resource(module, name ? FindResourceA(module, name, (const char *)RT_RCDATA) : NULL, out);
}

HRESULT WINAPI D3DX(CreateAsyncResourceLoaderW)(HMODULE module, const WCHAR *name, data_loader **out)
{
	return load_resource(module, name ? FindResourceW(module, name, (const WCHAR *)RT_RCDATA) : NULL, out);
}
