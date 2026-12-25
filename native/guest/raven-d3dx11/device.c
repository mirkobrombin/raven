/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Textures of the two devices: what they are, and their levels read and written by the processor. */
#include "helper.h"

HRESULT texture_open(ID3D11DeviceContext *context, resource_type *resource, texture *out)
{
	memset(out, 0, sizeof *out);
	if (!resource || (DIRECT3D == 11 && !context))
		return D3DERR_INVALIDCALL;
	out->resource = resource;
	out->context = context;
	out->height = out->depth = out->elements = 1;
	CALL(resource, GetType, &out->dimension);
	if (out->dimension == D3D(RESOURCE_DIMENSION_TEXTURE1D)) {
		D3D(TEXTURE1D_DESC) line;
		CALL((DEVICE_KIND(Texture1D) *)resource, GetDesc, &line);
		out->width = line.Width;
		out->levels = line.MipLevels;
		out->elements = line.ArraySize;
		out->format = line.Format;
		out->usage = line.Usage;
		out->misc = line.MiscFlags;
	} else if (out->dimension == D3D(RESOURCE_DIMENSION_TEXTURE2D)) {
		D3D(TEXTURE2D_DESC) flat;
		CALL((DEVICE_KIND(Texture2D) *)resource, GetDesc, &flat);
		if (flat.SampleDesc.Count > 1)
			return D3DERR_INVALIDCALL;
		out->width = flat.Width;
		out->height = flat.Height;
		out->levels = flat.MipLevels;
		out->elements = flat.ArraySize;
		out->format = flat.Format;
		out->usage = flat.Usage;
		out->misc = flat.MiscFlags;
	} else if (out->dimension == D3D(RESOURCE_DIMENSION_TEXTURE3D)) {
		D3D(TEXTURE3D_DESC) solid;
		CALL((DEVICE_KIND(Texture3D) *)resource, GetDesc, &solid);
		out->width = solid.Width;
		out->height = solid.Height;
		out->depth = solid.Depth;
		out->levels = solid.MipLevels;
		out->format = solid.Format;
		out->usage = solid.Usage;
		out->misc = solid.MiscFlags;
	} else
		return D3DERR_INVALIDCALL;
	out->pixels = pixels_of(out->format, &out->srgb);
	if (!out->pixels)
		return D3DERR_INVALIDCALL;
	CALL(resource, GetDevice, &out->device);
	return S_OK;
}

void texture_close(texture *self)
{
	if (self->device)
		CALL(self->device, Release);
	self->device = NULL;
}

HRESULT texture_room(const texture *self, UINT level, picture *out)
{
	memset(out, 0, sizeof *out);
	out->format = self->pixels;
	out->width = out->whole_width = MAX(self->width >> level, 1);
	out->height = out->whole_height = MAX(self->height >> level, 1);
	out->depth = MAX(self->depth >> level, 1);
	out->row_pitch = row_bytes(self->pixels, out->width);
	out->slice_pitch = out->row_pitch * row_count(self->pixels, out->height);
	out->bits = ALLOC((size_t)out->slice_pitch * out->depth);
	return out->bits ? S_OK : E_OUTOFMEMORY;
}

HRESULT texture_create(device_type *device, const texture *shape, UINT bind, UINT access, const D3D(SUBRESOURCE_DATA) *data, resource_type **out)
{
#if DIRECT3D == 10
	/* Direct3D 10 ends at the depth stencil; the devices here also make what only Direct3D 11 has. */
	if (bind >= D3D10_BIND_DEPTH_STENCIL << 1)
		return E_INVALIDARG;
#endif
	if (shape->dimension == D3D(RESOURCE_DIMENSION_TEXTURE1D)) {
		const D3D(TEXTURE1D_DESC) line = {shape->width, shape->levels, shape->elements, shape->format, shape->usage, bind, access, shape->misc};
		return CALL(device, CreateTexture1D, &line, data, (DEVICE_KIND(Texture1D) **)out);
	}
	if (shape->dimension == D3D(RESOURCE_DIMENSION_TEXTURE3D)) {
		const D3D(TEXTURE3D_DESC) solid = {shape->width, shape->height, shape->depth, shape->levels, shape->format, shape->usage, bind, access, shape->misc};
		return CALL(device, CreateTexture3D, &solid, data, (DEVICE_KIND(Texture3D) **)out);
	}
	const D3D(TEXTURE2D_DESC) flat = {shape->width, shape->height, shape->levels, shape->elements, shape->format, {1, 0}, shape->usage, bind, access, shape->misc};
	return CALL(device, CreateTexture2D, &flat, data, (DEVICE_KIND(Texture2D) **)out);
}
