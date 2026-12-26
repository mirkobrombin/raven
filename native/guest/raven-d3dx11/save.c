/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Textures written as files: DDS holds all of one, the other kinds its first level. */
#include "helper.h"

#include <d3dcompiler.h>
#include <wincodec.h>

IWICImagingFactory *image_codecs(void);

/* The formats DDS files had names for before those of DXGI: numbers of Direct3D 9's, or four letters. */
static const struct {
	BYTE format, bits;
	DWORD name;
} old_names[] = {
	{DXGI_FORMAT_R32G32B32A32_FLOAT, 128, D3DFMT_A32B32G32R32F}, {DXGI_FORMAT_R16G16B16A16_FLOAT, 64, D3DFMT_A16B16G16R16F},
	{DXGI_FORMAT_R16G16B16A16_UNORM, 64, D3DFMT_A16B16G16R16}, {DXGI_FORMAT_R16G16B16A16_SNORM, 64, D3DFMT_Q16W16V16U16},
	{DXGI_FORMAT_R32G32_FLOAT, 64, D3DFMT_G32R32F}, {DXGI_FORMAT_R16G16_FLOAT, 32, D3DFMT_G16R16F}, {DXGI_FORMAT_R32_FLOAT, 32, D3DFMT_R32F},
	{DXGI_FORMAT_R16_FLOAT, 16, D3DFMT_R16F}, {DXGI_FORMAT_R8G8_B8G8_UNORM, 16, D3DFMT_R8G8_B8G8}, {DXGI_FORMAT_G8R8_G8B8_UNORM, 16, D3DFMT_G8R8_G8B8},
	{DXGI_FORMAT_BC1_UNORM, 4, D3DFMT_DXT1}, {DXGI_FORMAT_BC2_UNORM, 4, D3DFMT_DXT3}, {DXGI_FORMAT_BC3_UNORM, 8, D3DFMT_DXT5},
	{DXGI_FORMAT_BC4_UNORM, 8, FORMAT_BC4}, {DXGI_FORMAT_BC4_SNORM, 8, FORMAT_BC4_SIGNED},
	{DXGI_FORMAT_BC5_UNORM, 8, NAMED_FORMAT('A', 'T', 'I', '2')}, {DXGI_FORMAT_BC5_SNORM, 8, FORMAT_BC5_SIGNED},
};

/* And the ones told by where their channels lie. */
static const struct {
	BYTE format, bits, flags;
	DWORD masks[4];
} old_masks[] = {
	{DXGI_FORMAT_R10G10B10A2_UNORM, 32, 0x41, {0x3ff00000, 0xffc00, 0x3ff, 0xc0000000}},
	{DXGI_FORMAT_R8G8B8A8_UNORM, 32, 0x41, {0xff, 0xff00, 0xff0000, 0xff000000}},
	{DXGI_FORMAT_R16G16_UNORM, 32, 0x40, {0xffff, 0xffff0000, 0, 0}},
	{DXGI_FORMAT_A8_UNORM, 8, 2, {0, 0, 0, 0xff}},
};

/* Writes the header, if there is a place for it, and tells its size. */
static size_t dds_header(const texture *self, DWORD header[37])
{
	const BOOL cube = self->misc & D3D(RESOURCE_MISC_TEXTURECUBE), solid = self->dimension == D3D(RESOURCE_DIMENSION_TEXTURE3D);
	const UINT elements = cube ? self->elements / 6 : self->elements;
	BOOL named = FALSE;
	memset(header, 0, 37 * sizeof *header);
	header[0] = 0x20534444;
	header[1] = 124;
	header[2] = 6;
	header[3] = self->height;
	header[4] = self->width;
	header[5] = row_bytes(self->pixels, self->width);
	header[6] = solid ? self->depth : 0;
	header[7] = self->levels;
	header[19] = 32;
	header[27] = 0x1000 | (self->levels > 1 ? 0x400000 : 0) | (cube ? 8 : 0);
	header[28] = cube ? 0xfe00 : solid ? 0x200000 : 0;
	if (elements == 1 && self->dimension != D3D(RESOURCE_DIMENSION_TEXTURE1D)) {
		for (size_t index = 0; index < COUNT(old_names) && !named; ++index) {
			if (old_names[index].format != self->format)
				continue;
			header[20] = 4;
			header[21] = old_names[index].name;
			header[22] = old_names[index].bits;
			named = TRUE;
		}
		for (size_t index = 0; index < COUNT(old_masks) && !named; ++index) {
			if (old_masks[index].format != self->format)
				continue;
			header[20] = old_masks[index].flags;
			header[22] = old_masks[index].bits;
			memcpy(header + 23, old_masks[index].masks, sizeof old_masks[index].masks);
			named = TRUE;
		}
	}
	if (named)
		return 32 * sizeof *header;
	header[20] = 4;
	header[21] = NAMED_FORMAT('D', 'X', '1', '0');
	header[32] = self->format;
	header[33] = self->dimension;
	header[34] = cube ? D3D(RESOURCE_MISC_TEXTURECUBE) : 0;
	header[35] = elements;
	return 37 * sizeof *header;
}

static HRESULT save_dds(const texture *self, ID3D10Blob **out)
{
	DWORD header[37];
	const size_t start = dds_header(self, header);
	const UINT count = self->levels * self->elements;
	picture *const parts = ALLOC(count * sizeof *parts);
	size_t size = start;
	HRESULT result = parts ? S_OK : E_OUTOFMEMORY;
	for (UINT index = 0; SUCCEEDED(result) && index < count; ++index) {
		result = texture_read(self, index / self->levels, index % self->levels, &parts[index]);
		size += (size_t)parts[index].slice_pitch * parts[index].depth;
	}
	if (SUCCEEDED(result))
		result = D3DCreateBlob(size, out);
	if (SUCCEEDED(result)) {
		BYTE *at = CALL(*out, GetBufferPointer);
		memcpy(at, header, start);
		at += start;
		for (UINT index = 0; index < count; ++index) {
			const size_t own = (size_t)parts[index].slice_pitch * parts[index].depth;
			memcpy(at, parts[index].bits, own);
			at += own;
		}
	}
	for (UINT index = 0; parts && index < count; ++index)
		FREE(parts[index].bits);
	FREE(parts);
	return result;
}

/* The pixels the system's codecs know by the names of the few formats saved so. */
static const GUID *codec_pixels(DXGI_FORMAT format)
{
	switch (format) {
	case DXGI_FORMAT_R32G32B32A32_FLOAT: return &GUID_WICPixelFormat128bppRGBAFloat;
	case DXGI_FORMAT_R16G16B16A16_FLOAT: return &GUID_WICPixelFormat64bppRGBAHalf;
	case DXGI_FORMAT_R8G8B8A8_UNORM: return &GUID_WICPixelFormat32bppRGBA;
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DIRECT3D == 11 ? &GUID_WICPixelFormat32bppRGBA : NULL;
	case DXGI_FORMAT_R16_UNORM: return &GUID_WICPixelFormat16bppGray;
	default: return NULL;
	}
}

static HRESULT encode(IWICImagingFactory *factory, const GUID *container, const GUID *pixels, const picture *from, IStream *stream)
{
	IWICBitmapEncoder *encoder = NULL;
	IWICBitmapFrameEncode *frame = NULL;
	IWICBitmap *bitmap = NULL;
	IWICFormatConverter *converter = NULL;
	WICPixelFormatGUID kept = *pixels;
	HRESULT result = CALL(factory, CreateEncoder, container, NULL, &encoder);
	if (SUCCEEDED(result))
		result = CALL(encoder, Initialize, stream, WICBitmapEncoderNoCache);
	if (SUCCEEDED(result))
		result = CALL(encoder, CreateNewFrame, &frame, NULL);
	if (SUCCEEDED(result))
		result = CALL(frame, Initialize, NULL);
	if (SUCCEEDED(result))
		result = CALL(frame, SetSize, from->width, from->height);
	/* The dots to an inch that files say they have. */
	if (SUCCEEDED(result))
		result = CALL(frame, SetResolution, 72, 72);
	if (SUCCEEDED(result))
		result = CALL(frame, SetPixelFormat, &kept);
	if (SUCCEEDED(result))
		result = CALL(factory, CreateBitmapFromMemory, from->width, from->height, pixels, from->row_pitch, from->slice_pitch, from->bits, &bitmap);
	IWICBitmapSource *source = (IWICBitmapSource *)bitmap;
	/* The file's kind may only hold other pixels than these. */
	if (SUCCEEDED(result) && !IsEqualGUID(&kept, pixels)) {
		result = CALL(factory, CreateFormatConverter, &converter);
		if (SUCCEEDED(result))
			result = CALL(converter, Initialize, source, &kept, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom);
		source = (IWICBitmapSource *)converter;
	}
	if (SUCCEEDED(result))
		result = CALL(frame, WriteSource, source, NULL);
	if (SUCCEEDED(result))
		result = CALL(frame, Commit);
	if (SUCCEEDED(result))
		result = CALL(encoder, Commit);
	if (converter)
		CALL(converter, Release);
	if (bitmap)
		CALL(bitmap, Release);
	if (frame)
		CALL(frame, Release);
	if (encoder)
		CALL(encoder, Release);
	return result;
}

static HRESULT save_coded(const texture *self, const GUID *container, ID3D10Blob **out)
{
	const GUID *const pixels = codec_pixels(self->format);
	IWICImagingFactory *const factory = image_codecs();
	IStream *stream = NULL;
	picture level = {NULL};
	STATSTG state;
	HGLOBAL memory;
	if (!pixels || !factory || self->dimension == D3D(RESOURCE_DIMENSION_TEXTURE3D))
		return E_FAIL;
	HRESULT result = texture_read(self, 0, 0, &level);
	if (SUCCEEDED(result))
		result = CreateStreamOnHGlobal(NULL, TRUE, &stream);
	if (SUCCEEDED(result))
		result = encode(factory, container, pixels, &level, stream);
	if (SUCCEEDED(result))
		result = CALL(stream, Stat, &state, STATFLAG_NONAME);
	if (SUCCEEDED(result))
		result = GetHGlobalFromStream(stream, &memory);
	if (SUCCEEDED(result))
		result = D3DCreateBlob((SIZE_T)state.cbSize.QuadPart, out);
	if (SUCCEEDED(result)) {
		memcpy(CALL(*out, GetBufferPointer), GlobalLock(memory), (size_t)state.cbSize.QuadPart);
		GlobalUnlock(memory);
	}
	if (stream)
		CALL(stream, Release);
	FREE(level.bits);
	return result;
}

HRESULT WINAPI D3DX(SaveTextureToMemory)(CONTEXT_FIRST resource_type *resource, image_kind kind, ID3D10Blob **out, UINT flags)
{
	static const struct { image_kind kind; const GUID *container; } coded[] = {{D3DX_BMP, &GUID_ContainerFormatBmp}, {D3DX_JPG, &GUID_ContainerFormatJpeg},
		{D3DX_PNG, &GUID_ContainerFormatPng}, {D3DX_TIFF, &GUID_ContainerFormatTiff}, {D3DX_WMP, &GUID_ContainerFormatWmp}};
	texture self;
	if (flags || !out)
		return E_INVALIDARG;
	*out = NULL;
	HRESULT result = texture_open(CONTEXT, resource, &self);
	if (SUCCEEDED(result)) {
		if (kind == D3DX_DDS)
			result = save_dds(&self, out);
		else {
			result = E_INVALIDARG;
			for (size_t index = 0; index < COUNT(coded); ++index)
				if (coded[index].kind == kind)
					result = save_coded(&self, coded[index].container, out);
		}
	}
	texture_close(&self);
	return result;
}

HRESULT WINAPI D3DX(SaveTextureToFileW)(CONTEXT_FIRST resource_type *resource, image_kind kind, const WCHAR *path)
{
	ID3D10Blob *blob = NULL;
	DWORD done;
	if (!path)
		return E_INVALIDARG;
	HRESULT result = D3DX(SaveTextureToMemory)(FIRST_CONTEXT resource, kind, &blob, 0);
	if (FAILED(result))
		return result;
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE || !WriteFile(file, CALL(blob, GetBufferPointer), (DWORD)CALL(blob, GetBufferSize), &done, NULL))
		result = HRESULT_FROM_WIN32(GetLastError());
	if (file != INVALID_HANDLE_VALUE)
		CloseHandle(file);
	CALL(blob, Release);
	return result;
}

HRESULT WINAPI D3DX(SaveTextureToFileA)(CONTEXT_FIRST resource_type *resource, image_kind kind, const char *path)
{
	WCHAR *const wide = path ? wide_text(path) : NULL;
	const HRESULT result = wide ? D3DX(SaveTextureToFileW)(FIRST_CONTEXT resource, kind, wide) : path ? E_OUTOFMEMORY : E_INVALIDARG;
	FREE(wide);
	return result;
}
