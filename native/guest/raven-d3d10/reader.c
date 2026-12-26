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

/* A shader written where it is set is a variable without a name of its own. */
static variable *read_inline(reader *self, UINT state, UINT code, UINT outputs)
{
	static const struct {
		const char *name;
		D3D10_SHADER_VARIABLE_TYPE kind;
	} kinds[STAGES] = {{"vertexshader", D3D10_SVT_VERTEXSHADER}, {"geometryshader", D3D10_SVT_GEOMETRYSHADER}, {"pixelshader", D3D10_SVT_PIXELSHADER}};
	const enum stage stage = state == PASS_VERTEX ? STAGE_VERTEX : state == PASS_GEOMETRY ? STAGE_GEOMETRY : STAGE_PIXEL;
	variable *const own = reserve(self, 1, sizeof *own);
	type *const type = reserve(self, 1, sizeof *type);
	if (!own || !type)
		return NULL;
	type->iface.lpVtbl = (void *)&type_methods;
	type->valid = TRUE;
	type->name = kinds[stage].name;
	type->form = D3D10_SVC_OBJECT;
	type->kind = kinds[stage].kind;
	own->name = "$Anonymous";
	build(self, own, type, NULL);
	shader *const shader = reserve_things(self, own, sizeof *shader);
	if (!shader)
		return NULL;
	shader->is_inline = TRUE;
	read_shader(self, shader, stage, code, outputs);
	return own;
}

/* Whether a state takes what a variable is: numbers for most, and one kind of object for the others. */
static BOOL suits(const variable *own, UINT state)
{
	static const BYTE kinds[] = {[PASS_RASTER] = KIND_RASTER, [PASS_DEPTH] = KIND_DEPTH, [PASS_BLEND] = KIND_BLEND, [PASS_TARGET] = KIND_TARGET,
		[PASS_DEPTH_TARGET] = KIND_DEPTH_TARGET, [PASS_MIPS] = KIND_RESOURCE, [PASS_VERTEX] = KIND_SHADER, [PASS_PIXEL] = KIND_SHADER, [PASS_GEOMETRY] = KIND_SHADER};
	if (!state_takes_object(state))
		return own->bytes && (own->kind == KIND_SCALAR || own->kind == KIND_VECTOR);
	return state >= COUNT(kinds) ? own->kind == KIND_RESOURCE : own->kind == kinds[state];
}

static void read_assignment(reader *self, assignment *own, enum owner owner)
{
	enum { CONSTANT = 1, VARIABLE, ELEMENT, CHOSEN_ELEMENT, COMPUTED_ELEMENT, COMPUTED, INLINE_SHADER };
	own->state = next(self);
	own->index = next(self);
	const UINT kind = next(self), at = next(self);
	if (FAILED(self->result) || !state_fits(own->state, own->index, owner)) {
		self->result = E_FAIL;
		return;
	}
	const BOOL takes_shader = own->state == PASS_VERTEX || own->state == PASS_GEOMETRY || own->state == PASS_PIXEL;
	own->source = FROM_VARIABLE;
	switch (kind) {
	case CONSTANT: {
		const UINT count = data_word(self, at, 0);
		own->source = FROM_CONSTANT;
		own->constant = count < self->data_size / 8 ? (const UINT *)data_at(self, at, (1 + 2 * count) * sizeof(UINT)) : NULL;
		if (!own->constant)
			self->result = E_FAIL;
		else if (takes_shader) {
			own->source = FROM_VARIABLE;
			own->variable = read_inline(self, own->state, 0, 0);
		}
		return;
	}
	case VARIABLE:
		own->variable = variable_named(self, at);
		break;
	case ELEMENT:
		own->source = FROM_ELEMENT;
		own->variable = variable_named(self, data_word(self, at, 0));
		own->element = data_word(self, at, 1);
		if (SUCCEEDED(self->result) && own->element >= things_of(own->variable))
			self->result = E_FAIL;
		break;
	case CHOSEN_ELEMENT:
		own->source = FROM_ELEMENT;
		own->variable = variable_named(self, data_word(self, at, 0));
		own->chooser = variable_named(self, data_word(self, at, 1));
		if (SUCCEEDED(self->result) && own->chooser->kind != KIND_SCALAR)
			self->result = E_FAIL;
		break;
	case COMPUTED_ELEMENT:
		own->source = FROM_ELEMENT;
		own->variable = variable_named(self, data_word(self, at, 0));
		own->expression = expression_at(self, data_word(self, at, 1));
		break;
	case COMPUTED:
		own->source = FROM_EXPRESSION;
		own->expression = expression_at(self, at);
		if (state_takes_object(own->state))
			self->result = E_FAIL;
		return;
	case INLINE_SHADER:
		own->variable = takes_shader ? read_inline(self, own->state, data_word(self, at, 0), data_word(self, at, 1)) : NULL;
		break;
	default:
		self->result = E_FAIL;
	}
	if (SUCCEEDED(self->result) && (!own->variable || !suits(own->variable, own->state)))
		self->result = E_FAIL;
}

static assignment *read_assignments(reader *self, UINT count, enum owner owner)
{
	assignment *const list = count ? reserve(self, count, sizeof *list) : NULL;
	for (UINT index = 0; SUCCEEDED(self->result) && index < count; ++index)
		read_assignment(self, &list[index], owner);
	return list;
}

/* ---- buffers ---- */

static HRESULT make_buffer(effect *of, buffer_data *self, BOOL texture)
{
	const D3D10_BUFFER_DESC desc = {self->size, D3D10_USAGE_DEFAULT, texture ? D3D10_BIND_SHADER_RESOURCE : D3D10_BIND_CONSTANT_BUFFER, 0, 0};
	D3D10_SHADER_RESOURCE_VIEW_DESC view = {.Format = DXGI_FORMAT_R32G32B32A32_UINT, .ViewDimension = D3D10_SRV_DIMENSION_BUFFER};
	HRESULT result = self->size ? CALL(of->device, CreateBuffer, &desc, NULL, &self->own) : S_OK;
	view.Buffer.ElementOffset = 0;
	view.Buffer.ElementWidth = self->size / 16;
	if (SUCCEEDED(result) && texture && self->size)
		result = CALL(of->device, CreateShaderResourceView, (ID3D10Resource *)self->own, &view, &self->own_view);
	self->changed = TRUE;
	return result;
}

static UINT shared_flag(const effect *of)
{
	return of->is_pool ? D3D10_EFFECT_VARIABLE_POOLED : 0;
}

/* A variable a child shares is the pool's, which has to have one of the same name and kind. */
static variable *pool_variable(reader *self, const char *name, const type *type, BOOL buffer)
{
	UINT element;
	variable *const found = name && self->of->pool ? effect_variable(self->of->pool, name, buffer, &element) : NULL;
	if (SUCCEEDED(self->result) && !self->of->pool)
		self->result = E_FAIL;
	if (found && (!type || (found->type->form == type->form && found->type->kind == type->kind && found->type->elements == type->elements &&
		found->type->rows == type->rows && found->type->columns == type->columns && found->type->unpacked == type->unpacked)))
		return found;
	if (SUCCEEDED(self->result))
		self->result = E_INVALIDARG;
	return NULL;
}

static void read_shared_buffer(reader *self)
{
	const char *const name = text_at(self, next(self));
	next(self);
	next(self);
	const UINT count = next(self);
	next(self);
	variable *const own = pool_variable(self, name, NULL, TRUE);
	for (UINT index = 0; own && SUCCEEDED(self->result) && index < count; ++index) {
		const char *const variable_name = text_at(self, next(self));
		const type *const type = read_type(self, next(self), 0);
		self->at += 4;
		pool_variable(self, variable_name, type, FALSE);
	}
}

static void read_buffer(reader *self)
{
	enum { TEXTURE = 1, PLACED = 4, NOWHERE = 0xffffffff };
	effect *const of = self->of;
	variable *const own = reserve(self, 1, sizeof *own);
	type *const type = reserve(self, 1, sizeof *type);
	buffer_data *const data = reserve(self, 1, sizeof *data);
	if (!own || !type || !data)
		return;
	own->name = text_at(self, next(self));
	data->size = next(self);
	const BOOL texture = (next(self) & TEXTURE) != 0;
	const UINT count = next(self);
	own->bind = next(self);
	own->flags = shared_flag(of) | (own->bind != NOWHERE ? D3D10_EFFECT_VARIABLE_EXPLICIT_BIND_POINT : 0);
	read_annotations(self, &own->annotations, &own->annotation_count);
	if (FAILED(self->result) || data->size > LARGEST_BUFFER || data->size % 16 || count > of->variable_room - of->variable_count) {
		self->result = FAILED(self->result) ? self->result : E_FAIL;
		return;
	}
	type->iface.lpVtbl = (void *)&type_methods;
	type->valid = TRUE;
	type->name = texture ? "tbuffer" : "cbuffer";
	type->form = D3D10_SVC_OBJECT;
	type->kind = texture ? D3D10_SVT_TBUFFER : D3D10_SVT_CBUFFER;
	type->unpacked = type->stride = data->size;
	type->members = reserve(self, count, sizeof *type->members);
	data->data = reserve(self, 1, MAX(data->size, 16));
	variable_init(own, of, KIND_BUFFER, type);
	own->bytes = data->data;
	own->at.buffer = data;
	own->members = reserve(self, count, sizeof *own->members);
	of->buffers[of->buffer_count++] = own;
	for (UINT index = 0; SUCCEEDED(self->result) && index < count; ++index) {
		variable *const part = &own->members[index];
		member *const place = &type->members[index];
		place->name = part->name = text_at(self, next(self));
		place->type = read_type(self, next(self), 0);
		place->semantic = part->semantic = text_at(self, next(self));
		place->offset = part->offset = next(self);
		const UINT value = next(self);
		part->flags = shared_flag(of) | (next(self) & PLACED ? D3D10_EFFECT_VARIABLE_EXPLICIT_BIND_POINT : 0);
		part->bind = part->offset;
		part->buffer = own;
		read_annotations(self, &part->annotations, &part->annotation_count);
		if (SUCCEEDED(self->result) && (place->type->form == D3D10_SVC_OBJECT || part->offset > data->size || place->type->unpacked > data->size - part->offset))
			self->result = E_FAIL;
		if (FAILED(self->result))
			return;
		build(self, part, place->type, data->data + part->offset);
		read_value(self, place->type, value, data->data + part->offset);
		type->packed += place->type->packed;
		type->member_count = index + 1;
		of->variables[of->variable_count++] = part;
	}
	if (SUCCEEDED(self->result))
		self->result = make_buffer(of, data, texture);
}

/* ---- objects ---- */

static void read_states(reader *self, variable *own)
{
	const enum owner owner = own->kind == KIND_BLEND ? OWNER_BLEND : own->kind == KIND_DEPTH ? OWNER_DEPTH : own->kind == KIND_RASTER ? OWNER_RASTER : OWNER_SAMPLER;
	state_block *const states = reserve_things(self, own, sizeof *states);
	for (UINT index = 0; SUCCEEDED(self->result) && index < things_of(own); ++index) {
		state_block *const state = &states[index];
		const UINT count = next(self);
		state->assignments = read_assignments(self, count, owner);
		state->assignment_count = SUCCEEDED(self->result) ? count : 0;
		for (UINT place = 0; place < state->assignment_count; ++place)
			state->changes |= state->assignments[place].source != FROM_CONSTANT;
		if (SUCCEEDED(self->result))
			self->result = state_make(own, state);
	}
}

static void read_shaders(reader *self, variable *own, BOOL streamed)
{
	const enum stage stage = own->type->kind == D3D10_SVT_VERTEXSHADER ? STAGE_VERTEX : own->type->kind == D3D10_SVT_GEOMETRYSHADER ? STAGE_GEOMETRY : STAGE_PIXEL;
	shader *const shaders = reserve_things(self, own, sizeof *shaders);
	for (UINT index = 0; SUCCEEDED(self->result) && index < things_of(own); ++index) {
		const UINT code = next(self), outputs = streamed ? next(self) : 0;
		read_shader(self, &shaders[index], stage, code, outputs);
	}
}

static void read_object(reader *self, BOOL shared)
{
	enum { KIND_WORD = 6, STREAMED = 8, NOWHERE = 0xffffffff };
	effect *const of = self->of;
	const char *const name = text_at(self, next(self));
	const UINT type_at = next(self);
	type *const type = read_type(self, type_at, 0);
	const char *const semantic = text_at(self, next(self));
	const UINT bind = next(self);
	if (SUCCEEDED(self->result) && (type->form != D3D10_SVC_OBJECT || (!shared && of->variable_count == of->variable_room)))
		self->result = E_FAIL;
	if (FAILED(self->result))
		return;
	if (shared) {
		pool_variable(self, name, type, FALSE);
		return;
	}
	variable *const own = reserve(self, 1, sizeof *own);
	if (!own)
		return;
	of->variables[of->variable_count++] = own;
	own->name = name;
	own->semantic = semantic;
	own->bind = bind;
	own->flags = shared_flag(of) | (bind != NOWHERE ? D3D10_EFFECT_VARIABLE_EXPLICIT_BIND_POINT : 0);
	build(self, own, type, NULL);
	if (FAILED(self->result))
		return;
	switch (own->kind) {
	case KIND_STRING: read_texts(self, own); break;
	case KIND_BLEND: case KIND_DEPTH: case KIND_RASTER: case KIND_SAMPLER: read_states(self, own); break;
	case KIND_SHADER: read_shaders(self, own, data_word(self, type_at, KIND_WORD) == STREAMED); break;
	default: reserve_things(self, own, sizeof(IUnknown *)); break;
	}
	read_annotations(self, &own->annotations, &own->annotation_count);
	for (UINT index = 0; own->elements && index < type->elements; ++index) {
		own->elements[index].annotations = own->annotations;
		own->elements[index].annotation_count = own->annotation_count;
	}
}

/* ---- techniques ---- */

static void read_pass(reader *self, pass *own)
{
	own->iface.lpVtbl = (void *)&pass_methods;
	own->effect = self->of;
	own->name = text_at(self, next(self));
	const UINT count = next(self);
	read_annotations(self, &own->annotations, &own->annotation_count);
	if (SUCCEEDED(self->result))
		own->assignments = read_assignments(self, count, OWNER_PASS);
	own->assignment_count = SUCCEEDED(self->result) ? count : 0;
}

static void read_technique(reader *self, technique *own)
{
	own->iface.lpVtbl = (void *)&technique_methods;
	own->effect = self->of;
	own->name = text_at(self, next(self));
	const UINT count = next(self);
	read_annotations(self, &own->annotations, &own->annotation_count);
	own->passes = count ? reserve(self, count, sizeof *own->passes) : NULL;
	for (UINT index = 0; SUCCEEDED(self->result) && index < count; ++index) {
		read_pass(self, &own->passes[index]);
		own->pass_count = index + 1;
	}
}

/* ---- the file ---- */

HRESULT effect_read(effect *of, const BYTE *data, SIZE_T size)
{
	enum { TAG_4_0 = 0xfeff1001, TAG_4_1 = 0xfeff1011 };
	UINT header[HEADER_WORDS], length = 0;
	const BYTE *part = find_part(data, size, "FX10", &length);
	if (!part || length < sizeof header)
		return E_FAIL;
	/* The effect outlives what the program gave. */
	of->file = keep(of, length);
	if (!of->file)
		return E_OUTOFMEMORY;
	memcpy(of->file, part, length);
	memcpy(header, of->file, sizeof header);
	length -= sizeof header;
	if ((header[HEADER_TAG] != TAG_4_0 && header[HEADER_TAG] != TAG_4_1) || header[HEADER_DATA] > length)
		return E_FAIL;
	reader self = {of, of->file + sizeof header, of->file + sizeof header + header[HEADER_DATA], header[HEADER_DATA], (length - header[HEADER_DATA]) / sizeof(UINT), 0,
		S_OK};
	const UINT64 variables = (UINT64)header[HEADER_NUMBERS] + header[HEADER_OBJECTS];
	if (header[HEADER_BUFFERS] > length || variables > length)
		return E_FAIL;
	of->variable_room = (UINT)variables;
	of->buffers = reserve(&self, header[HEADER_BUFFERS], sizeof *of->buffers);
	of->variables = reserve(&self, of->variable_room, sizeof *of->variables);
	for (UINT index = 0; SUCCEEDED(self.result) && index < header[HEADER_BUFFERS]; ++index)
		read_buffer(&self);
	for (UINT index = 0; SUCCEEDED(self.result) && index < header[HEADER_OBJECTS]; ++index)
		read_object(&self, FALSE);
	for (UINT index = 0; SUCCEEDED(self.result) && index < header[HEADER_SHARED_BUFFERS]; ++index)
		read_shared_buffer(&self);
	for (UINT index = 0; SUCCEEDED(self.result) && index < header[HEADER_SHARED_OBJECTS]; ++index)
		read_object(&self, TRUE);
	of->techniques = reserve(&self, header[HEADER_TECHNIQUES], sizeof *of->techniques);
	for (UINT index = 0; SUCCEEDED(self.result) && index < header[HEADER_TECHNIQUES]; ++index) {
		read_technique(&self, &of->techniques[index]);
		of->technique_count = index + 1;
	}
	return self.result;
}
