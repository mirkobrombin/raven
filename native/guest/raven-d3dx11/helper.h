/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of d3dx10_43.dll and d3dx11_43.dll share. The images are the work of the parts of d3dx9_43.dll that know pixels and files. */
#pragma once

#include "../raven-d3dx9/d3dx.h"

#include "interface.h"

#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)

#if DIRECT3D == 11
#define CONTEXT context
#define FIRST_CONTEXT context,
#else
#define CONTEXT NULL
#define FIRST_CONTEXT
typedef struct ID3D11DeviceContext ID3D11DeviceContext;
#endif

/* How the pixels of a format lie, and whether its colors are kept as screens show them. Null for a format the library does not take. */
const pixel_format *pixels_of(DXGI_FORMAT id, BOOL *srgb);
/* Whether pixels can be made of others at all: two of the compressed formats are only copied. */
BOOL is_convertible(const pixel_format *format);
/* The format an image of Direct3D 9's becomes. */
DXGI_FORMAT format_from_old(D3DFORMAT id);

/* An image file, as the library tells of it, and its pixels. */
typedef struct {
	image_info info;
	const pixel_format *format;
	BOOL srgb;
	const BYTE *bits;
	size_t size;
	image_file coded;
} image;

HRESULT image_open(const void *data, SIZE_T size, BOOL pixels, image *out);
BOOL image_part(const image *file, UINT element, UINT level, picture *out);
void image_close(image *file);

/* A texture of any dimension. */
typedef struct {
	resource_type *resource;
	device_type *device;
	ID3D11DeviceContext *context;
	D3D(RESOURCE_DIMENSION) dimension;
	UINT width, height, depth, levels, elements, misc;
	DXGI_FORMAT format;
	D3D(USAGE) usage;
	const pixel_format *pixels;
	BOOL srgb;
} texture;

HRESULT texture_open(ID3D11DeviceContext *context, resource_type *resource, texture *out);
void texture_close(texture *self);
/* The size of a level, whose bits the caller frees. */
HRESULT texture_room(const texture *self, UINT level, picture *out);
HRESULT texture_read(const texture *self, UINT element, UINT level, picture *out);
/* Puts back the box of the level that changed: all of it when there is none. */
HRESULT texture_write(const texture *self, UINT element, UINT level, const D3D(BOX) *box, const picture *from);
HRESULT texture_create(device_type *device, const texture *shape, UINT bind, UINT access, const D3D(SUBRESOURCE_DATA) *data, resource_type **out);

/* A level that is made of the one before it, kept as floats in the colors of its format. */
typedef struct {
	picture kept;
	BOOL srgb;
} level_chain;

HRESULT convert(const picture *to, BOOL to_srgb, const picture *from, BOOL from_srgb, DWORD filter);
HRESULT chain_start(level_chain *chain, const picture *from, const pixel_format *kept, BOOL srgb);
HRESULT chain_next(level_chain *chain, UINT width, UINT height, UINT depth, DWORD filter);
void chain_end(level_chain *chain);
BOOL filter_of(UINT given, UINT usual, BOOL zero_is_usual, DWORD *out);
HRESULT create_from_image(device_type *device, const void *data, SIZE_T size, image_load_info *load, resource_type **out);

/* A loader and what to do with what it loads, now or on the threads of a pump. The two are gone afterwards. */
HRESULT work(data_loader *loader, HRESULT made, data_processor *processor, thread_pump *pump, HRESULT *result, void **object);
