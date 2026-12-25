/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Reads compiled effects. After a header with the counts of everything come the texts, types, values and shaders, which the rest names by
 * their places, and then the buffers, objects and techniques one after the other. Nothing in a file is trusted: a place that is not in it ends
 * the reading. */
#include "effect.h"

/* The words of the header. */
enum {
	HEADER_TAG, HEADER_BUFFERS, HEADER_NUMBERS, HEADER_OBJECTS, HEADER_SHARED_BUFFERS, HEADER_SHARED_NUMBERS, HEADER_SHARED_OBJECTS, HEADER_TECHNIQUES,
	HEADER_DATA, HEADER_WORDS = 19
};

enum { DEEPEST_TYPE = 16, LARGEST_BUFFER = 65536 };

typedef struct {
	effect *of;
	const BYTE *data, *words;
	UINT data_size, word_count, at;
	HRESULT result;
} reader;

static UINT next(reader *self)
{
	UINT value = 0;
	if (self->at < self->word_count)
		memcpy(&value, self->words + self->at++ * sizeof value, sizeof value);
	else
		self->result = E_FAIL;
	return value;
}

static void *reserve(reader *self, UINT count, size_t size)
{
	/* No thing takes less than a byte of the file. */
	void *const place = count > self->data_size + self->word_count * sizeof(UINT) ? NULL : keep(self->of, MAX(count, 1) * size);
	if (!place && SUCCEEDED(self->result))
		self->result = E_OUTOFMEMORY;
	return place;
}

/* What is at a place of the data, which is zero for nothing. */
static const BYTE *data_at(reader *self, UINT at, UINT size)
{
	if (at && at <= self->data_size && size <= self->data_size - at)
		return self->data + at;
	self->result = E_FAIL;
	return NULL;
}

static UINT data_word(reader *self, UINT at, UINT index)
{
	const BYTE *const from = data_at(self, at, (index + 1) * sizeof(UINT));
	UINT value = 0;
	if (from)
		memcpy(&value, from + index * sizeof value, sizeof value);
	return value;
}

static const char *text_at(reader *self, UINT at)
{
	if (!at)
		return NULL;
	if (at < self->data_size && memchr(self->data + at, 0, self->data_size - at))
		return (const char *)self->data + at;
	self->result = E_FAIL;
	return NULL;
}

/* A size and as many bytes. */
static const BYTE *sized_at(reader *self, UINT at, UINT *size)
{
	*size = at ? data_word(self, at, 0) : 0;
	return *size && *size < self->data_size ? data_at(self, at + sizeof(UINT), *size) : NULL;
}

/* ---- types ---- */

static const D3D10_SHADER_VARIABLE_TYPE object_kinds[] = {
	[1] = D3D10_SVT_STRING, D3D10_SVT_BLEND, D3D10_SVT_DEPTHSTENCIL, D3D10_SVT_RASTERIZER, D3D10_SVT_PIXELSHADER, D3D10_SVT_VERTEXSHADER, D3D10_SVT_GEOMETRYSHADER,
	D3D10_SVT_GEOMETRYSHADER, D3D10_SVT_TEXTURE, D3D10_SVT_TEXTURE1D, D3D10_SVT_TEXTURE1DARRAY, D3D10_SVT_TEXTURE2D, D3D10_SVT_TEXTURE2DARRAY,
	D3D10_SVT_TEXTURE2DMS, D3D10_SVT_TEXTURE2DMSARRAY, D3D10_SVT_TEXTURE3D, D3D10_SVT_TEXTURECUBE, [19] = D3D10_SVT_RENDERTARGETVIEW, D3D10_SVT_DEPTHSTENCILVIEW,
	D3D10_SVT_SAMPLER, D3D10_SVT_BUFFER, D3D10_SVT_TEXTURECUBEARRAY
};
