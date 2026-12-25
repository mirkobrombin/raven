/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What is done with the bytes: the information of an image, a texture or a view of one, and compiled or preprocessed text. */
#include "helper.h"

#include <d3dcompiler.h>

enum what { GIVES_INFO, GIVES_TEXTURE, GIVES_VIEW, COMPILES, PREPROCESSES };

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
	case COMPILES:
		return D3DCompile(data, size, self->name, self->defines, self->include, self->entry, self->profile, self->flags, self->effect_flags, self->code, self->errors);
	default:
		return D3DPreprocess(data, size, self->name, self->defines, self->include, self->code, self->errors);
	}
}

static HRESULT WINAPI task_make(data_processor *iface, void **object)
{
	task *const self = (task *)iface;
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
