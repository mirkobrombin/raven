/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The functions that take a source from memory, a file or a resource and do one thing with it. */
#include "helper.h"

/* Each function in its five forms. MAKE makes the processor, named after NAME and TEXT when it says where the source is from. */
#define FROM_MEMORY(name, before, after, make, object) \
	HRESULT WINAPI D3DX(name##FromMemory)(PASS before const void *data, SIZE_T size, PASS after) \
	{ \
		data_loader *loader = NULL; \
		data_processor *processor = NULL; \
		HRESULT made = D3DX(CreateAsyncMemoryLoader)(data, size, &loader); \
		if (SUCCEEDED(made)) \
			made = make; \
		return work(loader, made, processor, pump, result, (void **)(object)); \
	}
#define FROM_ONE_PLACE(name, before, after, make, object, place, from, open) \
	HRESULT WINAPI D3DX(name##From##place)(PASS before PASS from, PASS after) \
	{ \
		data_loader *loader = NULL; \
		data_processor *processor = NULL; \
		HRESULT made = open; \
		if (SUCCEEDED(made)) \
			made = make; \
		return work(loader, made, processor, pump, result, (void **)(object)); \
	}
#define FROM_ALL(name, before, after, make, object) \
	FROM_MEMORY(name, before, after, make, object) \
	FROM_ONE_PLACE(name, before, after, make, object, FileA, (const char *path), D3DX(CreateAsyncFileLoaderA)(path, &loader)) \
	FROM_ONE_PLACE(name, before, after, make, object, FileW, (const WCHAR *path), D3DX(CreateAsyncFileLoaderW)(path, &loader)) \
	FROM_ONE_PLACE(name, before, after, make, object, ResourceA, (HMODULE module, const char *resource), \
		D3DX(CreateAsyncResourceLoaderA)(module, resource, &loader)) \
	FROM_ONE_PLACE(name, before, after, make, object, ResourceW, (HMODULE module, const WCHAR *resource), \
		D3DX(CreateAsyncResourceLoaderW)(module, resource, &loader))

FROM_ALL(GetImageInfo, (), (thread_pump *pump, image_info *info, HRESULT *result), D3DX(CreateAsyncTextureInfoProcessor)(info, &processor), NULL)
FROM_ALL(CreateTexture, (device_type *device,), (image_load_info *load, thread_pump *pump, resource_type **texture, HRESULT *result),
	D3DX(CreateAsyncTextureProcessor)(device, load, &processor), texture)
FROM_ALL(CreateShaderResourceView, (device_type *device,), (image_load_info *load, thread_pump *pump, view_type **view, HRESULT *result),
	D3DX(CreateAsyncShaderResourceViewProcessor)(device, load, &processor), view)

static char *narrow_text(const WCHAR *text)
{
	const int size = text ? WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL) : 0;
	char *const out = size ? ALLOC(size) : NULL;
	if (out)
		WideCharToMultiByte(CP_ACP, 0, text, -1, out, size, NULL, NULL);
	return out;
}

/* A task keeps the name it is given, so one made here has to live as long: the loader that comes with it frees it. */
typedef struct {
	data_loader loader;
	data_loader *own;
	char *name;
} named_loader;

static HRESULT WINAPI named_load(data_loader *iface)
{
	return CALL(((named_loader *)iface)->own, Load);
}

static HRESULT WINAPI named_open(data_loader *iface, void **data, SIZE_T *size)
{
	return CALL(((named_loader *)iface)->own, Decompress, data, size);
}

static HRESULT WINAPI named_leave(data_loader *iface)
{
	named_loader *const self = (named_loader *)iface;
	CALL(self->own, Destroy);
	FREE(self->name);
	FREE(self);
	return S_OK;
}

static HRESULT name_loader(HRESULT made, data_loader **loader, const WCHAR *wide, const char **name)
{
	static const data_loader_methods methods = {named_load, named_open, named_leave};
	if (FAILED(made) || !wide)
		return made;
	named_loader *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->loader.lpVtbl = &methods;
	self->own = *loader;
	*name = self->name = narrow_text(wide);
	*loader = &self->loader;
	return S_OK;
}
