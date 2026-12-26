/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Images written as files into a buffer. */
#include "d3dx.h"

#include <wincodec.h>

typedef struct {
	BYTE *data;
	size_t size, room;
	BOOL failed;
} writer;

static BYTE *extend(writer *out, size_t size)
{
	if (out->failed)
		return NULL;
	if (out->size + size > out->room) {
		const size_t room = MAX(out->size + size, out->room * 2);
		BYTE *const data = grow(out->data, room);
		if (!data) {
			out->failed = TRUE;
			return NULL;
		}
		out->data = data;
		out->room = room;
	}
	BYTE *const place = out->data + out->size;
	out->size += size;
	memset(place, 0, size);
	return place;
}

static void put(writer *out, const void *data, size_t size)
{
	BYTE *const place = extend(out, size);
	if (place)
		memcpy(place, data, size);
}

static HRESULT finish(writer *out, ID3DXBuffer **buffer)
{
	HRESULT result = out->failed ? E_OUTOFMEMORY : D3DXCreateBuffer((DWORD)out->size, buffer);
	if (SUCCEEDED(result))
		memcpy(ID3DXBuffer_GetBufferPointer(*buffer), out->data, out->size);
	FREE(out->data);
	return result;
}

/* The picture in another format, its rows one after the other with the pitch given. */
static BYTE *brought_to(const picture *from, D3DFORMAT format, UINT pitch, const PALETTEENTRY *palette)
{
	picture to = {format_of(format)};
	to.width = to.whole_width = from->width;
	to.height = to.whole_height = from->height;
	to.depth = 1;
	to.row_pitch = pitch;
	to.slice_pitch = pitch * from->height;
	to.palette = palette;
	to.bits = ALLOC((size_t)pitch * from->height);
	if (to.bits && FAILED(copy_picture(&to, from, D3DX_FILTER_NONE, 0))) {
		FREE(to.bits);
		return NULL;
	}
	return to.bits;
}

static BOOL has_alpha(const pixel_format *format)
{
	return format->bits[0] || format->kind == PIXEL_BLOCK;
}

static UINT number_text(char *out, UINT value)
{
	char turned[12];
	UINT length = 0;
	do
		turned[length++] = (char)('0' + value % 10);
	while (value /= 10);
	for (UINT index = 0; index < length; ++index)
		out[index] = turned[length - 1 - index];
	return length;
}

static HRESULT save_bitmap(writer *out, const picture *from, BOOL bare)
{
	const BOOL indexed = from->format->id == D3DFMT_P8 && from->palette, alpha = has_alpha(from->format);
	const UINT bytes = indexed ? 1 : alpha ? 4 : 3, pitch = (from->width * bytes + 3) & ~3u, colors = indexed ? 256 * 4 : 0;
	BYTE *const rows = brought_to(from, indexed ? D3DFMT_P8 : alpha ? D3DFMT_A8R8G8B8 : D3DFMT_R8G8B8, pitch, from->palette);
	if (!rows)
		return E_OUTOFMEMORY;
	const DWORD image = pitch * from->height, start = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + colors, whole = start + image;
	BITMAPINFOHEADER header = {sizeof header, (LONG)from->width, (LONG)from->height, 1, (WORD)(bytes * 8), BI_RGB, image, 0, 0, colors / 4, 0};
	if (!bare) {
		BYTE file[sizeof(BITMAPFILEHEADER)] = {'B', 'M'};
		memcpy(file + 2, &whole, 4);
		memcpy(file + 10, &start, 4);
		put(out, file, sizeof file);
	}
	put(out, &header, sizeof header);
	for (UINT index = 0; index < colors / 4; ++index) {
		const RGBQUAD color = {from->palette[index].peBlue, from->palette[index].peGreen, from->palette[index].peRed, 0};
		put(out, &color, sizeof color);
	}
	for (UINT y = from->height; y--;)
		put(out, rows + (size_t)y * pitch, pitch);
	FREE(rows);
	return S_OK;
}

static HRESULT save_targa(writer *out, const picture *from)
{
	const UINT bytes = has_alpha(from->format) ? 4 : 3;
	BYTE *const rows = brought_to(from, bytes == 4 ? D3DFMT_A8R8G8B8 : D3DFMT_R8G8B8, from->width * bytes, NULL);
	const BYTE header[18] = {[2] = 2, [12] = (BYTE)from->width, [13] = (BYTE)(from->width >> 8), [14] = (BYTE)from->height,
		[15] = (BYTE)(from->height >> 8), [16] = (BYTE)(bytes * 8), [17] = bytes == 4 ? 0x28 : 0x20};
	if (!rows)
		return E_OUTOFMEMORY;
	put(out, header, sizeof header);
	put(out, rows, (size_t)from->width * bytes * from->height);
	FREE(rows);
	return S_OK;
}

static HRESULT save_floats(writer *out, const picture *from, D3DXIMAGE_FILEFORMAT kind)
{
	D3DXVECTOR4 *const row = ALLOC(from->width * sizeof *row);
	char text[64];
	UINT length = 0;
	if (!row)
		return E_OUTOFMEMORY;
	if (kind == D3DXIFF_HDR) {
		static const char start[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y ";
		put(out, start, sizeof start - 1);
		length = number_text(text, from->height);
		memcpy(text + length, " +X ", 4);
		length += 4 + number_text(text + length + 4, from->width);
		text[length++] = '\n';
	} else {
		memcpy(text, kind == D3DXIFF_PFM ? "PF\n" : "P6\n", 3);
		length = 3 + number_text(text + 3, from->width);
		text[length++] = ' ';
		length += number_text(text + length, from->height);
		const char *const last = kind == D3DXIFF_PFM ? "\n-1.0\n" : "\n255\n";
		const UINT rest = kind == D3DXIFF_PFM ? 6 : 5;
		memcpy(text + length, last, rest);
		length += rest;
	}
	put(out, text, length);
	for (UINT y = 0; y < from->height; ++y) {
		read_pixels(from, kind == D3DXIFF_PFM ? from->height - 1 - y : y, 0, row);
		for (UINT x = 0; x < from->width; ++x) {
			const float parts[3] = {row[x].x, row[x].y, row[x].z};
			if (kind == D3DXIFF_PFM) {
				put(out, parts, sizeof parts);
				continue;
			}
			BYTE bytes[4] = {0};
			float by = 255.999f;
			if (kind == D3DXIFF_HDR) {
				const float most = MAX(MAX(parts[0], parts[1]), parts[2]);
				int exponent;
				by = most > 1e-32f ? (float)(frexp(most, &exponent) * 256 / most) : 0;
				bytes[3] = most > 1e-32f ? (BYTE)(exponent + 128) : 0;
			}
			for (int part = 0; part < 3; ++part)
				bytes[part] = (BYTE)MIN(MAX(parts[part] * by, 0.0f), 255.0f);
			put(out, bytes, kind == D3DXIFF_HDR ? 4 : 3);
		}
	}
	FREE(row);
	return S_OK;
}

IWICImagingFactory *image_codecs(void);

static HRESULT save_coded(writer *out, const picture *from, D3DXIMAGE_FILEFORMAT kind)
{
	IWICImagingFactory *const factory = image_codecs();
	const BOOL png = kind == D3DXIFF_PNG, alpha = png && has_alpha(from->format);
	const BOOL deep = png && (from->format->bits[1] > 8 || from->format->kind == PIXEL_HALF || from->format->kind == PIXEL_FLOAT);
	const D3DFORMAT format = deep ? D3DFMT_A16B16G16R16 : alpha ? D3DFMT_A8R8G8B8 : D3DFMT_R8G8B8;
	const UINT pitch = row_bytes(format_of(format), from->width);
	BYTE *const rows = factory ? brought_to(from, format, pitch, NULL) : NULL;
	IWICBitmapEncoder *encoder = NULL;
	IWICBitmapFrameEncode *frame = NULL;
	IWICBitmap *bitmap = NULL;
	IStream *stream = NULL;
	if (!rows)
		return E_FAIL;
	WICPixelFormatGUID own = deep ? GUID_WICPixelFormat64bppRGBA : alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
	const WICPixelFormatGUID wanted = own;
	HRESULT result = CreateStreamOnHGlobal(NULL, TRUE, &stream);
	if (SUCCEEDED(result))
		result = IWICImagingFactory_CreateEncoder(factory, png ? &GUID_ContainerFormatPng : &GUID_ContainerFormatJpeg, NULL, &encoder);
	if (SUCCEEDED(result))
		result = IWICBitmapEncoder_Initialize(encoder, stream, WICBitmapEncoderNoCache);
	if (SUCCEEDED(result))
		result = IWICBitmapEncoder_CreateNewFrame(encoder, &frame, NULL);
	if (SUCCEEDED(result))
		result = IWICBitmapFrameEncode_Initialize(frame, NULL);
	if (SUCCEEDED(result))
		result = IWICBitmapFrameEncode_SetSize(frame, from->width, from->height);
	if (SUCCEEDED(result))
		result = IWICBitmapFrameEncode_SetPixelFormat(frame, &own);
	if (SUCCEEDED(result))
		result = IWICImagingFactory_CreateBitmapFromMemory(factory, from->width, from->height, &wanted, pitch, pitch * from->height, rows, &bitmap);
	if (SUCCEEDED(result))
		result = IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)bitmap, NULL);
	if (SUCCEEDED(result))
		result = IWICBitmapFrameEncode_Commit(frame);
	if (SUCCEEDED(result))
		result = IWICBitmapEncoder_Commit(encoder);
	HGLOBAL memory;
	STATSTG state;
	if (SUCCEEDED(result) && SUCCEEDED(result = GetHGlobalFromStream(stream, &memory)) &&
		SUCCEEDED(result = IStream_Stat(stream, &state, STATFLAG_NONAME))) {
		put(out, GlobalLock(memory), (size_t)state.cbSize.QuadPart);
		GlobalUnlock(memory);
	}
	if (bitmap)
		IWICBitmap_Release(bitmap);
	if (frame)
		IWICBitmapFrameEncode_Release(frame);
	if (encoder)
		IWICBitmapEncoder_Release(encoder);
	if (stream)
		IStream_Release(stream);
	FREE(rows);
	return result;
}

/* DDS holds every level of every kind of texture in its own format. */
static void put_dds_header(writer *out, const picture *first, UINT levels, D3DRESOURCETYPE kind)
{
	const pixel_format *const format = first->format;
	DWORD header[32] = {0x20534444, 124, 0x1007, first->height, first->width};
	const BOOL block = format->kind == PIXEL_BLOCK, cube = kind == D3DRTYPE_CUBETEXTURE, volume = kind == D3DRTYPE_VOLUMETEXTURE;
	const UINT pitch = row_bytes(format, first->width);
	header[2] |= block ? 0x80000 : 8;
	header[5] = block ? pitch * row_count(format, first->height) : pitch;
	header[19] = 32;
	header[27] = 0x1000;
	if (levels > 1) {
		header[2] |= 0x20000;
		header[7] = levels;
		header[27] |= 0x400008;
	}
	if (volume) {
		header[2] |= 0x800000;
		header[6] = first->depth;
		header[28] = 0x200000;
		header[27] |= 8;
	}
	if (cube) {
		header[28] = 0xfe00;
		header[27] |= 8;
	}
	const BOOL wide = format->bytes > 4 || format->id == D3DFMT_Q16W16V16U16;
	if (format->kind == PIXEL_INDEXED) {
		header[20] = 0x20;
		header[22] = 8;
	} else if ((format->kind == PIXEL_PLAIN || format->kind == PIXEL_GRAY) && !wide) {
		const BOOL only_alpha = format->id == D3DFMT_A8;
		header[20] = only_alpha ? 2 : (format->is_signed ? 0x80000 : format->kind == PIXEL_GRAY ? 0x20000 : 0x40) | (format->bits[0] ? 1 : 0);
		header[22] = format->bytes * 8;
		static const BYTE places[4] = {26, 23, 24, 25};
		for (int channel = 0; channel < 4; ++channel)
			if (format->bits[channel])
				header[places[channel]] = ((1u << format->bits[channel]) - 1) << format->shifts[channel];
	} else {
		header[20] = 4;
		header[21] = format->id;
	}
	put(out, header, sizeof header);
	if (format->kind == PIXEL_INDEXED) {
		static const PALETTEENTRY none[256];
		put(out, first->palette ? first->palette : none, sizeof none);
	}
}

static void put_level(writer *out, const picture *from)
{
	const UINT unit = from->format->kind == PIXEL_BLOCK ? 4 : 1, bytes = row_bytes(from->format, from->width);
	for (UINT z = 0; z < from->depth; ++z)
		for (UINT row = 0; row < row_count(from->format, from->height); ++row)
			put(out, from->bits + (size_t)(from->z + z) * from->slice_pitch + (size_t)(from->y / unit + row) * from->row_pitch +
				row_bytes(from->format, from->x), bytes);
}

HRESULT save_pictures(ID3DXBuffer **buffer, D3DXIMAGE_FILEFORMAT kind, const picture *pictures, UINT levels, D3DRESOURCETYPE type)
{
	writer out = {NULL};
	HRESULT result = D3DERR_INVALIDCALL;
	if (kind == D3DXIFF_DDS) {
		put_dds_header(&out, pictures, levels, type);
		for (UINT index = 0; index < levels * (type == D3DRTYPE_CUBETEXTURE ? 6 : 1); ++index)
			put_level(&out, pictures + index);
		result = S_OK;
	} else if (kind == D3DXIFF_BMP || kind == D3DXIFF_DIB)
		result = save_bitmap(&out, pictures, kind == D3DXIFF_DIB);
	else if (kind == D3DXIFF_TGA)
		result = save_targa(&out, pictures);
	else if (kind == D3DXIFF_PPM || kind == D3DXIFF_PFM || kind == D3DXIFF_HDR)
		result = save_floats(&out, pictures, kind);
	else if (kind == D3DXIFF_JPG || kind == D3DXIFF_PNG)
		result = save_coded(&out, pictures, kind);
	if (FAILED(result)) {
		FREE(out.data);
		return result;
	}
	return finish(&out, buffer);
}
