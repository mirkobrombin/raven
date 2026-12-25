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

static type *read_type(reader *self, UINT at, UINT depth)
{
	enum { NAME, CLASS, ELEMENTS, UNPACKED, STRIDE, PACKED, REST };
	enum { NUMERIC = 1, OBJECT, STRUCTURE };
	static const D3D10_SHADER_VARIABLE_CLASS forms[] = {[1] = D3D10_SVC_SCALAR, D3D10_SVC_VECTOR, D3D10_SVC_MATRIX_ROWS};
	static const D3D10_SHADER_VARIABLE_TYPE scalars[] = {[1] = D3D10_SVT_FLOAT, D3D10_SVT_INT, D3D10_SVT_UINT, D3D10_SVT_BOOL};
	type *const own = reserve(self, 1, sizeof *own);
	if (!own || depth > DEEPEST_TYPE) {
		self->result = own ? E_FAIL : self->result;
		return &no_type;
	}
	const UINT class = data_word(self, at, CLASS), rest = data_word(self, at, REST);
	own->iface.lpVtbl = (void *)&type_methods;
	own->valid = TRUE;
	own->name = text_at(self, data_word(self, at, NAME));
	own->elements = data_word(self, at, ELEMENTS);
	own->unpacked = data_word(self, at, UNPACKED);
	own->stride = data_word(self, at, STRIDE);
	own->packed = data_word(self, at, PACKED);
	if (class == NUMERIC) {
		const UINT form = rest & 7, scalar = rest >> 3 & 31;
		if (form && form < COUNT(forms) && scalar && scalar < COUNT(scalars)) {
			own->form = form == 3 && rest >> 14 & 1 ? D3D10_SVC_MATRIX_COLUMNS : forms[form];
			own->kind = scalars[scalar];
			own->rows = rest >> 8 & 7;
			own->columns = rest >> 11 & 7;
		}
		if (!own->rows || own->rows > 4 || !own->columns || own->columns > 4)
			self->result = E_FAIL;
	} else if (class == OBJECT) {
		own->form = D3D10_SVC_OBJECT;
		if (rest < COUNT(object_kinds))
			own->kind = object_kinds[rest];
		if (!own->kind)
			self->result = E_FAIL;
	} else if (class == STRUCTURE) {
		own->form = D3D10_SVC_STRUCT;
		own->members = reserve(self, rest, sizeof *own->members);
		for (UINT index = 0; SUCCEEDED(self->result) && index < rest; ++index) {
			member *const part = &own->members[index];
			part->name = text_at(self, data_word(self, at, REST + 1 + index * 4));
			part->semantic = text_at(self, data_word(self, at, REST + 2 + index * 4));
			part->offset = data_word(self, at, REST + 3 + index * 4);
			part->type = read_type(self, data_word(self, at, REST + 4 + index * 4), depth + 1);
			own->member_count = index + 1;
		}
	} else {
		self->result = E_FAIL;
	}
	if (own->elements > MAX(self->data_size, LARGEST_BUFFER))
		self->result = E_FAIL;
	if (FAILED(self->result))
		return own;
	/* Every register of what the type says it is has to be in its size. */
	const UINT count = MAX(own->elements, 1), one = own->unpacked - (UINT)MIN((UINT64)own->unpacked, (UINT64)own->stride * (count - 1));
	const UINT registers = own->form == D3D10_SVC_MATRIX_COLUMNS ? own->columns : own->form == D3D10_SVC_MATRIX_ROWS ? own->rows : 1;
	const UINT lanes = own->form == D3D10_SVC_MATRIX_COLUMNS ? own->rows : own->columns;
	if (own->unpacked > LARGEST_BUFFER || (class != OBJECT && !own->stride) || (class == NUMERIC && one < (registers - 1) * 16 + lanes * 4))
		self->result = E_FAIL;
	for (UINT index = 0; index < own->member_count; ++index)
		if (own->members[index].offset > one || own->members[index].type->unpacked > one - own->members[index].offset)
			self->result = E_FAIL;
	own->element = own;
	if (own->elements) {
		own->element = reserve(self, 1, sizeof *own->element);
		if (!own->element)
			return own;
		*own->element = *own;
		own->element->elements = 0;
		own->element->unpacked = one;
		own->element->packed = own->packed / count;
		own->element->element = own->element;
	}
	return own;
}

/* Values are kept without gaps, and matrices by rows. */
static const BYTE *unpack(const type *type, const BYTE *from, BYTE *to)
{
	if (type->elements) {
		for (UINT index = 0; index < type->elements; ++index)
			from = unpack(type->element, from, to + index * type->stride);
		return from;
	}
	for (UINT index = 0; index < type->member_count; ++index)
		from = unpack(type->members[index].type, from, to + type->members[index].offset);
	const BOOL columns = type->form == D3D10_SVC_MATRIX_COLUMNS;
	for (UINT row = 0; row < type->rows; ++row)
		for (UINT column = 0; column < type->columns; ++column, from += sizeof(UINT))
			memcpy(to + (columns ? column * 16 + row * 4 : row * 16 + column * 4), from, sizeof(UINT));
	return from;
}

static UINT packed_size(const type *type)
{
	UINT size = type->rows * type->columns * sizeof(UINT);
	for (UINT index = 0; index < type->member_count; ++index)
		size += packed_size(type->members[index].type);
	return size * MAX(type->elements, 1);
}

static void read_value(reader *self, const type *type, UINT at, BYTE *to)
{
	const BYTE *const from = SUCCEEDED(self->result) && at ? data_at(self, at, packed_size(type)) : NULL;
	if (from)
		unpack(type, from, to);
}

/* ---- variables ---- */

/* The things an object variable names, and which of them each element is. */
static void *reserve_things(reader *self, variable *own, size_t size)
{
	BYTE *const things = reserve(self, things_of(own), size);
	own->at.objects = (void *)things;
	for (UINT index = 0; things && own->elements && index < own->type->elements; ++index)
		own->elements[index].at.objects = (void *)(things + index * size);
	return things;
}

static void build(reader *self, variable *own, type *type, BYTE *bytes)
{
	if (SUCCEEDED(self->result))
		self->result = variable_build(own, self->of, type, bytes);
}

static void read_texts(reader *self, variable *own)
{
	const char **const texts = reserve_things(self, own, sizeof *texts);
	for (UINT index = 0; SUCCEEDED(self->result) && index < things_of(own); ++index)
		texts[index] = text_at(self, next(self));
}

static void read_annotations(reader *self, variable **out, UINT *count)
{
	const UINT given = next(self);
	*out = given ? reserve(self, given, sizeof **out) : NULL;
	for (UINT index = 0; SUCCEEDED(self->result) && index < given; ++index) {
		variable *const own = &(*out)[index];
		own->name = text_at(self, next(self));
		own->flags = D3D10_EFFECT_VARIABLE_ANNOTATION;
		type *const type = read_type(self, next(self), 0);
		if (FAILED(self->result))
			break;
		if (type->form == D3D10_SVC_OBJECT) {
			if (type->kind != D3D10_SVT_STRING)
				self->result = E_FAIL;
			build(self, own, type, NULL);
			if (SUCCEEDED(self->result))
				read_texts(self, own);
		} else {
			BYTE *const bytes = reserve(self, 1, MAX(type->unpacked, 16));
			build(self, own, type, bytes);
			read_value(self, type, next(self), bytes);
		}
		*count = index + 1;
	}
}

/* ---- assignments ---- */

static variable *variable_named(reader *self, UINT at)
{
	UINT element;
	const char *const name = text_at(self, at);
	variable *const found = name ? effect_variable(self->of, name, FALSE, &element) : NULL;
	if (!found)
		self->result = E_FAIL;
	return found;
}

static expression *expression_at(reader *self, UINT at)
{
	UINT size;
	const BYTE *const code = sized_at(self, at, &size);
	expression *const own = code ? expression_open(self->of, code, size) : NULL;
	if (!own)
		self->result = E_FAIL;
	return own;
}

static void read_shader(reader *self, shader *own, enum stage stage, UINT code, UINT outputs)
{
	own->stage = stage;
	own->code = sized_at(self, code, &own->size);
	own->outputs = text_at(self, outputs);
	if (SUCCEEDED(self->result))
		self->result = shader_make(self->of, own);
}
