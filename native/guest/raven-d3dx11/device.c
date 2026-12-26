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

typedef struct {
	BYTE *bits;
	UINT row_pitch, slice_pitch;
} mapping;

static HRESULT map(const texture *self, resource_type *resource, UINT which, D3D(MAP) how, mapping *out)
{
#if DIRECT3D == 11
	D3D11_MAPPED_SUBRESOURCE mapped;
	const HRESULT result = CALL(self->context, Map, resource, which, how, 0, &mapped);
	out->bits = mapped.pData;
	out->row_pitch = mapped.RowPitch;
	out->slice_pitch = mapped.DepthPitch;
	return result;
#else
	void *bits = NULL;
	HRESULT result;
	memset(out, 0, sizeof *out);
	if (self->dimension == D3D10_RESOURCE_DIMENSION_TEXTURE1D)
		result = CALL((ID3D10Texture1D *)resource, Map, which, how, 0, &bits);
	else if (self->dimension == D3D10_RESOURCE_DIMENSION_TEXTURE2D) {
		D3D10_MAPPED_TEXTURE2D flat = {0};
		result = CALL((ID3D10Texture2D *)resource, Map, which, how, 0, &flat);
		bits = flat.pData;
		out->row_pitch = flat.RowPitch;
	} else {
		D3D10_MAPPED_TEXTURE3D solid = {0};
		result = CALL((ID3D10Texture3D *)resource, Map, which, how, 0, &solid);
		bits = solid.pData;
		out->row_pitch = solid.RowPitch;
		out->slice_pitch = solid.DepthPitch;
	}
	out->bits = bits;
	return result;
#endif
}

static void unmap(const texture *self, resource_type *resource, UINT which)
{
#if DIRECT3D == 11
	CALL(self->context, Unmap, resource, which);
#else
	if (self->dimension == D3D10_RESOURCE_DIMENSION_TEXTURE1D)
		CALL((ID3D10Texture1D *)resource, Unmap, which);
	else if (self->dimension == D3D10_RESOURCE_DIMENSION_TEXTURE2D)
		CALL((ID3D10Texture2D *)resource, Unmap, which);
	else
		CALL((ID3D10Texture3D *)resource, Unmap, which);
#endif
}

#if DIRECT3D == 11
#define DRAWER(self) (self)->context
#else
#define DRAWER(self) (self)->device
#endif

static void copy_rows(BYTE *to, UINT to_pitch, UINT to_slice, const BYTE *from, UINT from_pitch, UINT from_slice, UINT bytes, UINT rows, UINT slices)
{
	for (UINT z = 0; z < slices; ++z)
		for (UINT row = 0; row < rows; ++row)
			memcpy(to + (size_t)z * to_slice + (size_t)row * to_pitch, from + (size_t)z * from_slice + (size_t)row * from_pitch, bytes);
}

HRESULT texture_read(const texture *self, UINT element, UINT level, picture *out)
{
	const UINT which = level + element * self->levels, unit = self->pixels->kind == PIXEL_BLOCK ? 4 : self->pixels->kind == PIXEL_PAIR ? 2 : 1;
	resource_type *copy = self->resource;
	UINT place = which;
	mapping mapped;
	HRESULT result = texture_room(self, level, out);
	if (FAILED(result))
		return result;
	if (self->usage != D3D(USAGE_STAGING)) {
		/* A texture of this level alone, which has whole blocks. */
		texture shape = *self;
		shape.width = (out->width + unit - 1) / unit * unit;
		shape.height = unit == 4 ? (out->height + 3) / 4 * 4 : out->height;
		shape.depth = out->depth;
		shape.levels = shape.elements = 1;
		shape.misc = 0;
		shape.usage = D3D(USAGE_STAGING);
		copy = NULL;
		place = 0;
		result = texture_create(self->device, &shape, 0, D3D(CPU_ACCESS_READ), NULL, &copy);
		if (SUCCEEDED(result))
			CALL(DRAWER(self), CopySubresourceRegion, copy, 0, 0, 0, 0, self->resource, which, NULL);
	}
	if (SUCCEEDED(result))
		result = map(self, copy, place, D3D(MAP_READ), &mapped);
	if (SUCCEEDED(result)) {
		copy_rows(out->bits, out->row_pitch, out->slice_pitch, mapped.bits, mapped.row_pitch, mapped.slice_pitch, out->row_pitch,
			row_count(self->pixels, out->height), out->depth);
		unmap(self, copy, place);
	}
	if (copy && copy != self->resource)
		CALL(copy, Release);
	if (FAILED(result)) {
		FREE(out->bits);
		out->bits = NULL;
	}
	return result;
}

HRESULT texture_write(const texture *self, UINT element, UINT level, const D3D(BOX) *box, const picture *from)
{
	const UINT which = level + element * self->levels, unit = from->format->kind == PIXEL_BLOCK ? 4 : 1;
	mapping mapped;
	if (self->usage == D3D(USAGE_IMMUTABLE))
		return D3DERR_INVALIDCALL;
	if (self->usage == D3D(USAGE_DEFAULT)) {
		const BYTE *bits = from->bits;
		if (box)
			bits += (size_t)box->front * from->slice_pitch + (size_t)(box->top / unit) * from->row_pitch + row_bytes(from->format, box->left);
		CALL(DRAWER(self), UpdateSubresource, self->resource, which, box, bits, from->row_pitch, from->slice_pitch);
		return S_OK;
	}
	const HRESULT result = map(self, self->resource, which, self->usage == D3D(USAGE_DYNAMIC) ? D3D(MAP_WRITE_DISCARD) : D3D(MAP_WRITE), &mapped);
	if (SUCCEEDED(result)) {
		copy_rows(mapped.bits, mapped.row_pitch, mapped.slice_pitch, from->bits, from->row_pitch, from->slice_pitch, from->row_pitch,
			row_count(from->format, from->height), from->depth);
		unmap(self, self->resource, which);
	}
	return result;
}
