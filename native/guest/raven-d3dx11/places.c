/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The functions that take a source from memory, a file or a resource and do one thing with it. */
#include "helper.h"
#if DIRECT3D == 10
#include "drawing.h"
#endif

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

typedef struct {
	const char *name, *entry, *profile;
	const shader_macro *defines;
	ID3DInclude *include;
	UINT flags, effect_flags;
	thread_pump *pump;
	ID3D10Blob **code, **errors;
	HRESULT *result;
	BOOL compiles;
} shader_work;

static HRESULT shader(data_loader *loader, HRESULT made, const shader_work *wish)
{
	data_processor *processor = NULL;
	if (SUCCEEDED(made))
		made = wish->compiles ? D3DX(CreateAsyncCompilerProcessor)(wish->name, wish->defines, wish->include, wish->entry, wish->profile, wish->flags,
			wish->effect_flags, wish->code, wish->errors, &processor) :
			D3DX(CreateAsyncShaderPreprocessProcessor)(wish->name, wish->defines, wish->include, wish->code, wish->errors, &processor);
	return work(loader, made, processor, wish->pump, wish->result, NULL);
}

#define COMPILED const shader_macro *defines, ID3DInclude *include, const char *entry, const char *profile, UINT flags, UINT effect_flags, thread_pump *pump, \
	ID3D10Blob **code, ID3D10Blob **errors, HRESULT *result
#define PREPROCESSED const shader_macro *defines, ID3DInclude *include, thread_pump *pump, ID3D10Blob **code, ID3D10Blob **errors, HRESULT *result
#define COMPILE_WISH(name) {name, entry, profile, defines, include, flags, effect_flags, pump, code, errors, result, TRUE}
#define PREPROCESS_WISH(name) {name, NULL, NULL, defines, include, 0, 0, pump, code, errors, result, FALSE}

#define SHADER_FROM(what, arguments, wish_of) \
	HRESULT WINAPI D3DX(what##FromMemory)(const char *source, SIZE_T size, const char *name, arguments) \
	{ \
		const shader_work wish = wish_of(name); \
		data_loader *loader = NULL; \
		const HRESULT made = D3DX(CreateAsyncMemoryLoader)(source, size, &loader); \
		return shader(loader, made, &wish); \
	} \
	HRESULT WINAPI D3DX(what##FromFileA)(const char *path, arguments) \
	{ \
		const shader_work wish = wish_of(path); \
		data_loader *loader = NULL; \
		const HRESULT made = D3DX(CreateAsyncFileLoaderA)(path, &loader); \
		return shader(loader, made, &wish); \
	} \
	HRESULT WINAPI D3DX(what##FromFileW)(const WCHAR *path, arguments) \
	{ \
		shader_work wish = wish_of(NULL); \
		data_loader *loader = NULL; \
		const HRESULT made = name_loader(D3DX(CreateAsyncFileLoaderW)(path, &loader), &loader, path, &wish.name); \
		return shader(loader, made, &wish); \
	} \
	HRESULT WINAPI D3DX(what##FromResourceA)(HMODULE module, const char *resource, const char *name, arguments) \
	{ \
		const shader_work wish = wish_of(name); \
		data_loader *loader = NULL; \
		const HRESULT made = D3DX(CreateAsyncResourceLoaderA)(module, resource, &loader); \
		return shader(loader, made, &wish); \
	} \
	HRESULT WINAPI D3DX(what##FromResourceW)(HMODULE module, const WCHAR *resource, const WCHAR *name, arguments) \
	{ \
		shader_work wish = wish_of(NULL); \
		data_loader *loader = NULL; \
		const HRESULT made = name_loader(D3DX(CreateAsyncResourceLoaderW)(module, resource, &loader), &loader, name, &wish.name); \
		return shader(loader, made, &wish); \
	}

SHADER_FROM(Compile, COMPILED, COMPILE_WISH)
SHADER_FROM(PreprocessShader, PREPROCESSED, PREPROCESS_WISH)

#if DIRECT3D == 10
typedef struct {
	const char *name, *profile;
	const shader_macro *defines;
	ID3DInclude *include;
	UINT flags, effect_flags;
	ID3D10Device *device;
	ID3D10EffectPool *given;
	thread_pump *pump;
	ID3D10Blob **errors;
	HRESULT *result;
	void **object;
	BOOL is_pool;
} effect_work;

static HRESULT effect_of(data_loader *loader, HRESULT made, const effect_work *wish)
{
	data_processor *processor = NULL;
	if (SUCCEEDED(made))
		made = wish->is_pool ? D3DX10CreateAsyncEffectPoolCreateProcessor(wish->name, wish->defines, wish->include, wish->profile, wish->flags, wish->effect_flags,
			wish->device, wish->errors, &processor) :
			D3DX10CreateAsyncEffectCreateProcessor(wish->name, wish->defines, wish->include, wish->profile, wish->flags, wish->effect_flags, wish->device,
			wish->given, wish->errors, &processor);
	return work(loader, made, processor, wish->pump, wish->result, wish->object);
}

#define EFFECT_WISH(name) {name, profile, defines, include, flags, effect_flags, device, pool, pump, errors, result, (void **)effect, FALSE}
#define POOL_WISH(name) {name, profile, defines, include, flags, effect_flags, device, NULL, pump, errors, result, (void **)pool, TRUE}

#define EFFECT_FROM(kind, middle, wish_of) \
	HRESULT WINAPI D3DX10Create##kind##FromMemory(const void *data, SIZE_T size, const char *name, EFFECT_ARGUMENTS, PASS middle, EFFECT_ENDS) \
	{ \
		const effect_work wish = wish_of(name); \
		data_loader *loader = NULL; \
		const HRESULT made = D3DX10CreateAsyncMemoryLoader(data, size, &loader); \
		return effect_of(loader, made, &wish); \
	} \
	HRESULT WINAPI D3DX10Create##kind##FromFileA(const char *path, EFFECT_ARGUMENTS, PASS middle, EFFECT_ENDS) \
	{ \
		const effect_work wish = wish_of(path); \
		data_loader *loader = NULL; \
		const HRESULT made = D3DX10CreateAsyncFileLoaderA(path, &loader); \
		return effect_of(loader, made, &wish); \
	} \
	HRESULT WINAPI D3DX10Create##kind##FromFileW(const WCHAR *path, EFFECT_ARGUMENTS, PASS middle, EFFECT_ENDS) \
	{ \
		effect_work wish = wish_of(NULL); \
		data_loader *loader = NULL; \
		const HRESULT made = name_loader(D3DX10CreateAsyncFileLoaderW(path, &loader), &loader, path, &wish.name); \
		return effect_of(loader, made, &wish); \
	} \
	HRESULT WINAPI D3DX10Create##kind##FromResourceA(HMODULE module, const char *resource, const char *name, EFFECT_ARGUMENTS, PASS middle, EFFECT_ENDS) \
	{ \
		const effect_work wish = wish_of(name); \
		data_loader *loader = NULL; \
		const HRESULT made = D3DX10CreateAsyncResourceLoaderA(module, resource, &loader); \
		return effect_of(loader, made, &wish); \
	} \
	HRESULT WINAPI D3DX10Create##kind##FromResourceW(HMODULE module, const WCHAR *resource, const WCHAR *name, EFFECT_ARGUMENTS, PASS middle, EFFECT_ENDS) \
	{ \
		effect_work wish = wish_of(NULL); \
		data_loader *loader = NULL; \
		const HRESULT made = name_loader(D3DX10CreateAsyncResourceLoaderW(module, resource, &loader), &loader, name, &wish.name); \
		return effect_of(loader, made, &wish); \
	}

EFFECT_FROM(Effect, (ID3D10EffectPool *pool, thread_pump *pump, ID3D10Effect **effect), EFFECT_WISH)
EFFECT_FROM(EffectPool, (thread_pump *pump, ID3D10EffectPool **pool), POOL_WISH)
#endif

HRESULT WINAPI D3DX(CheckVersion)(UINT sdk, UINT helper)
{
	return sdk == D3D(SDK_VERSION) && helper == 43 ? S_OK : E_FAIL;
}
