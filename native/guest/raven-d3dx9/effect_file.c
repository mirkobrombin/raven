/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Compiled effects: the version, a block of names, types and values, then the words that give the tree of parameters, techniques and passes. */
#include "effect.h"

const char parameter_mark[MARK_SIZE] = "\1own parameter", technique_mark[MARK_SIZE] = "\1own technique", pass_mark[MARK_SIZE] = "\1own pass",
	block_mark[MARK_SIZE] = "\1own block";

typedef struct {
	const effect *owner;
	const BYTE *data;
	UINT size;
	const DWORD *at, *end;
	BOOL failed;
} reader;

/* A corrupt count must not take all memory before the file ends. */
enum { MOST = 1 << 20, DEEPEST = 32 };

BOOL is_sampler(D3DXPARAMETER_TYPE type)
{
	return type >= D3DXPT_SAMPLER && type <= D3DXPT_SAMPLERCUBE;
}

BOOL is_texture(D3DXPARAMETER_TYPE type)
{
	return type >= D3DXPT_TEXTURE && type <= D3DXPT_TEXTURECUBE;
}

BOOL is_shader(D3DXPARAMETER_TYPE type)
{
	return type == D3DXPT_PIXELSHADER || type == D3DXPT_VERTEXSHADER;
}

ULONG64 next_change(void)
{
	static ULONG64 last;
	return ++last;
}

static DWORD next(reader *from)
{
	if (from->at >= from->end) {
		from->failed = TRUE;
		return 0;
	}
	return *from->at++;
}

static DWORD word_at(reader *from, UINT offset)
{
	DWORD value;
	if (offset > from->size || from->size - offset < sizeof value) {
		from->failed = TRUE;
		return 0;
	}
	memcpy(&value, from->data + offset, sizeof value);
	return value;
}

static const char *name_at(reader *from, UINT offset)
{
	const DWORD length = word_at(from, offset);
	if (!length || from->failed)
		return NULL;
	if (length > from->size - offset - 4 || from->data[offset + 4 + length - 1]) {
		from->failed = TRUE;
		return NULL;
	}
	return (const char *)from->data + offset + 4;
}

static void *list_of(reader *from, UINT count, size_t size)
{
	void *const list = count && count < MOST ? ALLOC(count * size) : NULL;
	if (count && !list)
		from->failed = TRUE;
	return list;
}

/* ---- types ---- */

static void free_shape(parameter *own);

static void free_states(state_list *list)
{
	for (UINT index = 0; list->states && index < list->count; ++index) {
		effect_state *const state = &list->states[index];
		free_program(state->program);
		if (state->value)
			free_shape(state->value);
		FREE(state->value);
	}
	FREE(list->states);
}

static void free_shape(parameter *own)
{
	const UINT count = own->elements ? own->elements : own->members;
	for (UINT index = 0; own->children && index < count; ++index)
		free_shape(&own->children[index]);
	for (UINT index = 0; own->annotations && index < own->annotation_count; ++index)
		free_shape(&own->annotations[index]);
	if (own->sampler && !own->elements) {
		free_states(own->sampler);
		FREE(own->sampler);
	}
	if (own->top == own && own->block && !InterlockedDecrement(&own->block->references)) {
		drop_value(own, own->block->data);
		FREE(own->block);
	}
	FREE(own->children);
	FREE(own->annotations);
}

/* Reads the type at *offset and leaves it after it; the elements of an array have the array's own type. */
static void read_shape(reader *from, parameter *own, UINT *offset, parameter *top, UINT depth)
{
	const UINT start = *offset;
	memcpy(own->mark, parameter_mark, MARK_SIZE);
	own->top = top;
	own->type = word_at(from, start);
	own->class = word_at(from, start + 4);
	own->name = name_at(from, word_at(from, start + 8));
	own->semantic = name_at(from, word_at(from, start + 12));
	own->elements = word_at(from, start + 16);
	*offset = start + 20;
	if (from->failed || depth > DEEPEST)
		goto wrong;
	switch (own->class) {
	case D3DXPC_VECTOR:
		own->columns = word_at(from, *offset);
		own->rows = word_at(from, *offset + 4);
		*offset += 8;
		break;
	case D3DXPC_SCALAR:
	case D3DXPC_MATRIX_ROWS:
	case D3DXPC_MATRIX_COLUMNS:
		own->rows = word_at(from, *offset);
		own->columns = word_at(from, *offset + 4);
		*offset += 8;
		break;
	case D3DXPC_STRUCT:
		own->members = word_at(from, *offset);
		*offset += 4;
		break;
	case D3DXPC_OBJECT:
		if (own->type < D3DXPT_STRING || own->type > D3DXPT_VERTEXSHADER)
			goto wrong;
		break;
	default:
		goto wrong;
	}
	if (own->rows > 4 || own->columns > 4)
		goto wrong;
	const UINT after = *offset;
	if (own->elements) {
		own->children = list_of(from, own->elements, sizeof *own->children);
		const UINT elements = own->elements;
		for (UINT index = 0; !from->failed && index < elements; ++index) {
			parameter *const child = &own->children[index];
			/* An element is the array itself but for being one. */
			UINT again = after;
			*child = *own;
			child->elements = 0;
			child->children = NULL;
			if (child->class == D3DXPC_STRUCT) {
				child->children = list_of(from, child->members, sizeof *child->children);
				for (UINT member = 0; !from->failed && member < child->members; ++member) {
					read_shape(from, &child->children[member], &again, top, depth + 1);
					child->bytes += child->children[member].bytes;
				}
				*offset = again;
			} else {
				child->bytes = child->class == D3DXPC_OBJECT ? sizeof(void *) : child->rows * child->columns * 4;
			}
			own->bytes += child->bytes;
		}
	} else if (own->class == D3DXPC_STRUCT) {
		own->children = list_of(from, own->members, sizeof *own->children);
		for (UINT member = 0; !from->failed && member < own->members; ++member) {
			read_shape(from, &own->children[member], offset, top, depth + 1);
			own->bytes += own->children[member].bytes;
		}
	} else {
		own->bytes = own->class == D3DXPC_OBJECT ? sizeof(void *) : own->rows * own->columns * 4;
	}
	return;
wrong:
	from->failed = TRUE;
	own->elements = own->members = 0;
}

static void place_data(parameter *own, BYTE *data)
{
	const UINT count = own->elements ? own->elements : own->members;
	own->data = data;
	for (UINT index = 0; own->children && index < count; ++index) {
		place_data(&own->children[index], data);
		data += own->children[index].bytes;
	}
}

/* ---- values ---- */

/* What a value of a string, a texture or a shader holds is let go. */
void drop_value(const parameter *shape, void *data)
{
	const UINT count = shape->elements ? shape->elements : shape->members;
	BYTE *at = data;
	if (shape->children) {
		for (UINT index = 0; index < count; at += shape->children[index++].bytes)
			drop_value(&shape->children[index], at);
	} else if (shape->class == D3DXPC_OBJECT) {
		void *const own = *(void **)data;
		if (own && shape->type == D3DXPT_STRING)
			FREE(own);
		else if (own && !is_sampler(shape->type))
			IUnknown_Release((IUnknown *)own);
		*(void **)data = NULL;
	}
}

/* The value at `from` takes the place of the one at `data`. */
void keep_value(const parameter *shape, void *data, const void *from)
{
	const UINT count = shape->elements ? shape->elements : shape->members;
	if (shape->children) {
		BYTE *at = data;
		const BYTE *source = from;
		for (UINT index = 0; index < count; ++index) {
			keep_value(&shape->children[index], at, source);
			at += shape->children[index].bytes;
			source += shape->children[index].bytes;
		}
	} else if (shape->class != D3DXPC_OBJECT) {
		memmove(data, from, shape->bytes);
	} else if (!is_sampler(shape->type)) {
		void *own = *(void *const *)from;
		if (own && shape->type == D3DXPT_STRING)
			own = copy_text(own);
		else if (own)
			IUnknown_AddRef((IUnknown *)own);
		drop_value(shape, data);
		*(void **)data = own;
	}
}

static void read_states(reader *from, UINT *offset, state_list *out);

/* The numbers lie one after the other; an object is its number, a sampler its states. */
static void read_value(reader *from, parameter *own, UINT *offset)
{
	const UINT count = own->elements ? own->elements : own->members;
	if (own->children) {
		for (UINT index = 0; !from->failed && index < count; ++index)
			read_value(from, &own->children[index], offset);
	} else if (own->class != D3DXPC_OBJECT) {
		if (*offset > from->size || from->size - *offset < own->bytes)
			from->failed = TRUE;
		else
			memcpy(own->data, from->data + *offset, own->bytes);
		*offset += own->bytes;
	} else if (is_sampler(own->type)) {
		if ((own->sampler = ALLOC(sizeof *own->sampler)))
			read_states(from, offset, own->sampler);
		else
			from->failed = TRUE;
	} else {
		own->object = word_at(from, *offset);
		*offset += 4;
		if (own->object >= from->owner->object_count)
			from->failed = TRUE;
	}
}
