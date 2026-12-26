/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What is done with the bytes: the information of an image, a texture or a view of one, compiled or preprocessed text,
 * and effects and what they share. */
#include "helper.h"
#if DIRECT3D == 10
#include "drawing.h"
#endif

#include <d3dcompiler.h>

enum what { GIVES_INFO, GIVES_TEXTURE, GIVES_VIEW, GIVES_EFFECT, GIVES_POOL, COMPILES, PREPROCESSES };

typedef struct {
	data_processor processor;
	enum what what;
	device_type *device;
	image_info *info;
	image_load_info load;
	IUnknown *made;
	/* Of what is compiled. */
	const char *name, *entry, *profile;
	const shader_macro *defines;
	ID3DInclude *include;
	UINT flags, effect_flags;
	ID3D10Blob **code, **errors;
#if DIRECT3D == 10
	ID3D10EffectPool *pool;
#endif
	ID3D10Blob *compiled;
} task;

static HRESULT view_of(task *self, resource_type *texture)
{
	view_type *view = NULL;
	D3D(RESOURCE_DIMENSION) kind;
	D3D(TEXTURE2D_DESC) flat = {0};
	D3D(SHADER_RESOURCE_VIEW_DESC) cube = {0};
	CALL(texture, GetType, &kind);
	if (kind == D3D(RESOURCE_DIMENSION_TEXTURE2D))
		CALL((DEVICE_KIND(Texture2D) *)texture, GetDesc, &flat);
	/* Not every device takes six faces for a cube without being told. */
	const BOOL faces = (flat.MiscFlags & D3D(RESOURCE_MISC_TEXTURECUBE)) && flat.ArraySize == 6;
	cube.Format = flat.Format;
	cube.ViewDimension = CUBE_VIEW;
	cube.TextureCube.MipLevels = (UINT)-1;
	const HRESULT result = CALL(self->device, CreateShaderResourceView, texture, faces ? &cube : NULL, &view);
	CALL(texture, Release);
	self->made = (IUnknown *)view;
	return result;
}

static HRESULT tell(ID3D10Blob **errors, const char *text, HRESULT result)
{
	const SIZE_T size = (SIZE_T)lstrlenA(text) + 1;
	if (errors && SUCCEEDED(D3DCreateBlob(size, errors)))
		memcpy(CALL(*errors, GetBufferPointer), text, size);
	return result;
}

/* A profile is the short name of a kind and the model it is written for, such as fx_4_0. */
static BOOL is_profile(const char *text, const char *kinds)
{
	const char *at = text ? kinds : "";
	while (*at && (at[0] != text[0] || at[1] != text[1]))
		at += 2;
	return *at && text[2] == '_' && text[3] >= '0' && text[3] <= '9' && text[4] == '_';
}

/* An effect that is compiled already is taken as it is, with any profile. */
static HRESULT compile_effect(task *self, const void *data, SIZE_T size)
{
	static const char mark[] = {'D', 'X', 'B', 'C'};
	if (self->compiled)
		CALL(self->compiled, Release);
	self->compiled = NULL;
	if (self->errors)
		*self->errors = NULL;
	if (!size)
		return D3DERR_INVALIDCALL;
	if (size < sizeof mark || memcmp(data, mark, sizeof mark)) {
		if (!is_profile(self->profile, "fxvspsgshsdscstx"))
			return tell(self->errors, "error X3506: unrecognized compiler target\n", D3DERR_INVALIDCALL);
		if (!is_profile(self->profile, "fx"))
			return tell(self->errors, "error X3501: 'main': entrypoint not found\n", E_FAIL);
		return D3DCompile(data, size, self->name, self->defines, self->include, NULL, self->profile, self->flags, self->effect_flags, &self->compiled, self->errors);
	}
	const HRESULT result = D3DCreateBlob(size, &self->compiled);
	if (SUCCEEDED(result))
		memcpy(CALL(self->compiled, GetBufferPointer), data, size);
	return result;
}

static HRESULT WINAPI task_process(data_processor *iface, void *data, SIZE_T size)
{
	task *const self = (task *)iface;
	resource_type *texture = NULL;
	image file;
	HRESULT result;
	switch (self->what) {
	case GIVES_INFO:
		result = image_open(data, size, FALSE, &file);
		if (FAILED(result))
			return result;
		if (self->info)
			*self->info = file.info;
		image_close(&file);
		return S_OK;
	case GIVES_TEXTURE:
	case GIVES_VIEW:
		if (self->made)
			CALL(self->made, Release);
		self->made = NULL;
		result = create_from_image(self->device, data, size, &self->load, &texture);
		if (FAILED(result) || self->what == GIVES_TEXTURE) {
			self->made = (IUnknown *)texture;
			return result;
		}
		return view_of(self, texture);
	case GIVES_EFFECT:
	case GIVES_POOL:
		return compile_effect(self, data, size);
	case COMPILES:
		return D3DCompile(data, size, self->name, self->defines, self->include, self->entry, self->profile, self->flags, self->effect_flags, self->code, self->errors);
	default:
		return D3DPreprocess(data, size, self->name, self->defines, self->include, self->code, self->errors);
	}
}

#if DIRECT3D == 10
static HRESULT make_effect(task *self, void **object)
{
	if (!self->compiled || !object)
		return E_FAIL;
	void *const data = CALL(self->compiled, GetBufferPointer);
	const SIZE_T size = CALL(self->compiled, GetBufferSize);
	if (self->what == GIVES_POOL)
		return D3D10CreateEffectPoolFromMemory(data, size, self->effect_flags, self->device, (ID3D10EffectPool **)object);
	return D3D10CreateEffectFromMemory(data, size, self->effect_flags, self->device, self->pool, (ID3D10Effect **)object);
}
#endif

static HRESULT WINAPI task_make(data_processor *iface, void **object)
{
	task *const self = (task *)iface;
#if DIRECT3D == 10
	if (self->what == GIVES_EFFECT || self->what == GIVES_POOL)
		return make_effect(self, object);
#endif
	if (self->what != GIVES_TEXTURE && self->what != GIVES_VIEW)
		return S_OK;
	if (!self->made)
		return E_FAIL;
	if (object) {
		*object = self->made;
		self->made = NULL;
	}
	return S_OK;
}

static HRESULT WINAPI task_leave(data_processor *iface)
{
	task *const self = (task *)iface;
	if (self->made)
		CALL(self->made, Release);
	if (self->compiled)
		CALL(self->compiled, Release);
#if DIRECT3D == 10
	if (self->pool)
		CALL(self->pool, Release);
#endif
	if (self->device)
		CALL(self->device, Release);
	FREE(self);
	return S_OK;
}

static const data_processor_methods task_methods = {task_process, task_make, task_leave};

static task *new_task(enum what what, data_processor **out)
{
	task *const self = out ? ALLOC(sizeof *self) : NULL;
	if (self) {
		self->processor.lpVtbl = &task_methods;
		self->what = what;
		*out = &self->processor;
	}
	return self;
}

HRESULT WINAPI D3DX(CreateAsyncTextureInfoProcessor)(image_info *info, data_processor **out)
{
	task *const self = new_task(GIVES_INFO, out);
	if (!self)
		return E_OUTOFMEMORY;
	self->info = info;
	return S_OK;
}

static HRESULT image_task(enum what what, device_type *device, const image_load_info *load, data_processor **out)
{
	static const image_load_info usual = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, NULL};
	if (!device)
		return E_INVALIDARG;
	task *const self = new_task(what, out);
	if (!self)
		return E_OUTOFMEMORY;
	CALL(device, AddRef);
	self->device = device;
	self->load = load ? *load : usual;
	return S_OK;
}

HRESULT WINAPI D3DX(CreateAsyncTextureProcessor)(device_type *device, image_load_info *load, data_processor **out)
{
	return image_task(GIVES_TEXTURE, device, load, out);
}

HRESULT WINAPI D3DX(CreateAsyncShaderResourceViewProcessor)(device_type *device, image_load_info *load, data_processor **out)
{
	return image_task(GIVES_VIEW, device, load, out);
}

HRESULT WINAPI D3DX(CreateAsyncCompilerProcessor)(const char *name, const shader_macro *defines, ID3DInclude *include, const char *entry,
	const char *profile, UINT flags, UINT effect_flags, ID3D10Blob **code, ID3D10Blob **errors, data_processor **out)
{
	task *const self = new_task(COMPILES, out);
	if (!self)
		return E_OUTOFMEMORY;
	self->name = name;
	self->defines = defines;
	self->include = include;
	self->entry = entry;
	self->profile = profile;
	self->flags = flags;
	self->effect_flags = effect_flags;
	self->code = code;
	self->errors = errors;
	return S_OK;
}

HRESULT WINAPI D3DX(CreateAsyncShaderPreprocessProcessor)(const char *name, const shader_macro *defines, ID3DInclude *include, ID3D10Blob **text,
	ID3D10Blob **errors, data_processor **out)
{
	const HRESULT result = D3DX(CreateAsyncCompilerProcessor)(name, defines, include, NULL, NULL, 0, 0, text, errors, out);
	if (SUCCEEDED(result))
		((task *)*out)->what = PREPROCESSES;
	return result;
}

#if DIRECT3D == 10
static HRESULT effect_task(enum what what, const char *name, EFFECT_ARGUMENTS, ID3D10EffectPool *pool, ID3D10Blob **errors, data_processor **out)
{
	if (!device)
		return E_FAIL;
	if (errors)
		*errors = NULL;
	const HRESULT result = D3DX10CreateAsyncCompilerProcessor(name, defines, include, NULL, profile, flags, effect_flags, NULL, errors, out);
	if (FAILED(result))
		return result;
	task *const self = (task *)*out;
	self->what = what;
	self->device = device;
	CALL(device, AddRef);
	self->pool = pool;
	if (pool)
		CALL(pool, AddRef);
	return S_OK;
}

HRESULT WINAPI D3DX10CreateAsyncEffectCreateProcessor(const char *name, EFFECT_ARGUMENTS, ID3D10EffectPool *pool, ID3D10Blob **errors, data_processor **out)
{
	return effect_task(GIVES_EFFECT, name, defines, include, profile, flags, effect_flags, device, pool, errors, out);
}

HRESULT WINAPI D3DX10CreateAsyncEffectPoolCreateProcessor(const char *name, EFFECT_ARGUMENTS, ID3D10Blob **errors, data_processor **out)
{
	return effect_task(GIVES_POOL, name, defines, include, profile, flags, effect_flags, device, NULL, errors, out);
}
#endif
