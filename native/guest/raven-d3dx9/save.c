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
