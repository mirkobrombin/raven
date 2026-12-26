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
	/* The value goes first: its parts are told by the shapes of the children. */
	if (own->top == own && own->block && !InterlockedDecrement(&own->block->references)) {
		drop_value(own, own->block->data);
		FREE(own->block);
	}
	for (UINT index = 0; own->children && index < count; ++index)
		free_shape(&own->children[index]);
	for (UINT index = 0; own->annotations && index < own->annotation_count; ++index)
		free_shape(&own->annotations[index]);
	if (own->sampler && !own->elements) {
		free_states(own->sampler);
		FREE(own->sampler);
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

static void read_parameter(reader *from, parameter *own, UINT type, UINT value)
{
	read_shape(from, own, &type, own, 0);
	if (from->failed)
		return;
	own->block = ALLOC(sizeof *own->block + MAX(own->bytes, sizeof(void *)));
	if (!own->block) {
		from->failed = TRUE;
		return;
	}
	own->block->references = 1;
	own->block->changed = next_change();
	place_data(own, own->block->data);
	read_value(from, own, &value);
}

static void read_state(reader *from, const DWORD words[4], effect_state *out)
{
	out->operation = words[0];
	out->index = words[1];
	out->value = ALLOC(sizeof *out->value);
	if (out->value)
		read_parameter(from, out->value, words[2], words[3]);
	else
		from->failed = TRUE;
}

/* The states of a sampler lie among the values. */
static void read_states(reader *from, UINT *offset, state_list *out)
{
	const UINT count = word_at(from, *offset);
	*offset += 4;
	out->states = list_of(from, count, sizeof *out->states);
	out->count = out->states ? count : 0;
	for (UINT index = 0; !from->failed && index < out->count; ++index, *offset += 16) {
		const DWORD words[4] = {word_at(from, *offset), word_at(from, *offset + 4), word_at(from, *offset + 8), word_at(from, *offset + 12)};
		if (!from->failed)
			read_state(from, words, &out->states[index]);
	}
}

static parameter *read_annotations(reader *from, UINT count)
{
	parameter *const list = list_of(from, count, sizeof *list);
	for (UINT index = 0; !from->failed && index < count; ++index) {
		const UINT type = next(from), value = next(from);
		list[index].flags = D3DX_PARAMETER_ANNOTATION;
		read_parameter(from, &list[index], type, value);
	}
	return list;
}

/* ---- pools ---- */

static BOOL same_shape(const parameter *first, const parameter *second)
{
	const UINT count = first->elements ? first->elements : first->members;
	if (first->class != second->class || first->type != second->type || first->rows != second->rows || first->columns != second->columns ||
		first->elements != second->elements || first->members != second->members || first->bytes != second->bytes)
		return FALSE;
	if (!first->name != !second->name || (first->name && strcmp(first->name, second->name)))
		return FALSE;
	for (UINT index = 0; index < count; ++index)
		if (!same_shape(&first->children[index], &second->children[index]))
			return FALSE;
	return TRUE;
}

/* A shared parameter takes the value that an effect of the pool has for it. */
static void share_value(const effect_pool *pool, parameter *own)
{
	if (!(own->flags & D3DX_PARAMETER_SHARED) || !own->name || is_sampler(own->type) || is_shader(own->type))
		return;
	for (const effect *each = pool->effects; each; each = each->next_in_pool)
		for (UINT index = 0; index < each->parameter_count; ++index) {
			const parameter *const other = &each->parameters[index];
			if (!(other->flags & D3DX_PARAMETER_SHARED) || !same_shape(other, own))
				continue;
			drop_value(own, own->block->data);
			FREE(own->block);
			own->block = other->block;
			InterlockedIncrement(&own->block->references);
			place_data(own, own->block->data);
			return;
		}
}

static void join_pool(effect *self, effect_pool *pool)
{
	for (UINT index = 0; index < self->parameter_count; ++index)
		share_value(pool, &self->parameters[index]);
	self->pool = pool;
	self->next_in_pool = pool->effects;
	pool->effects = self;
	pool->ID3DXEffectPool_iface.lpVtbl->AddRef(&pool->ID3DXEffectPool_iface);
}

static void leave_pool(effect *self)
{
	effect **at = &self->pool->effects;
	while (*at && *at != self)
		at = &(*at)->next_in_pool;
	if (*at)
		*at = self->next_in_pool;
	self->pool->ID3DXEffectPool_iface.lpVtbl->Release(&self->pool->ID3DXEffectPool_iface);
	self->pool = NULL;
}

/* ---- objects ---- */

/* Strings and shaders are made once the whole tree is read, as their bytes come last. */
static void make_objects(effect *self, parameter *own)
{
	const UINT count = own->elements ? own->elements : own->members;
	if (own->children) {
		for (UINT index = 0; index < count; ++index)
			make_objects(self, &own->children[index]);
		return;
	}
	if (own->class != D3DXPC_OBJECT || is_sampler(own->type) || !own->object)
		return;
	effect_object *const object = &self->objects[own->object];
	if (!object->size)
		return;
	if (own->type == D3DXPT_STRING) {
		*(char **)own->data = object->data[object->size - 1] ? NULL : copy_text((const char *)object->data);
	} else if (is_shader(own->type)) {
		const DWORD *const code = (const DWORD *)object->data;
		const DWORD kind = own->type == D3DXPT_PIXELSHADER ? 0xffff : 0xfffe;
		/* A device that does not take the shader leaves it out: ValidateTechnique says so. */
		if (object->size < 8 || *code >> 16 != kind)
			return;
		if (self->device && kind == 0xffff)
			IDirect3DDevice9_CreatePixelShader(self->device, code, (IDirect3DPixelShader9 **)own->data);
		else if (self->device)
			IDirect3DDevice9_CreateVertexShader(self->device, code, (IDirect3DVertexShader9 **)own->data);
		if (!object->program)
			object->program = load_program(self, object->data, object->size, TRUE);
	}
}

static void make_state_objects(effect *self, state_list *list)
{
	for (UINT index = 0; index < list->count; ++index)
		make_objects(self, list->states[index].value);
}

static void make_all(effect *self, parameter *list, UINT count)
{
	for (UINT index = 0; index < count; ++index) {
		parameter *const own = &list[index];
		make_objects(self, own);
		make_all(self, own->annotations, own->annotation_count);
		if (own->sampler)
			make_state_objects(self, own->sampler);
		else if (is_sampler(own->type))
			for (UINT element = 0; element < own->elements; ++element)
				make_state_objects(self, own->children[element].sampler);
	}
}

/* What a state takes from elsewhere: a parameter by its name, or the program that computes its value or chooses an element of an array. */
static void read_resource(reader *from, effect *self)
{
	const UINT technique = next(from), at = next(from), element = next(from), index = next(from), usage = next(from), size = next(from);
	const BYTE *const bytes = (const BYTE *)from->at;
	state_list *list = NULL;
	if (from->failed || size > (UINT)((const BYTE *)from->end - bytes)) {
		from->failed = TRUE;
		return;
	}
	from->at += (size + 3) / 4;
	if (technique == ~0u && at < self->parameter_count) {
		const parameter *own = &self->parameters[at];
		if (element != ~0u && own->children)
			own = element < own->elements ? &own->children[element] : NULL;
		list = own ? own->sampler : NULL;
	} else if (technique < self->technique_count && at < self->techniques[technique].pass_count) {
		list = &self->techniques[technique].passes[at].list;
	}
	if (!list || index >= list->count) {
		from->failed = TRUE;
		return;
	}
	effect_state *const state = &list->states[index];
	parameter *const value = state->value;
	switch (usage) {
	case 0:
		if (is_shader(value->type)) {
			effect_object *const object = &self->objects[value->object];
			object->data = bytes;
			object->size = size;
		} else {
			state->source = SOURCE_EXPRESSION;
			state->program = load_program(self, bytes, size, FALSE);
			from->failed |= !state->program;
		}
		break;
	case 1:
		state->source = SOURCE_PARAMETER;
		state->referenced = size && !bytes[size - 1] ? find_parameter(self, (const char *)bytes) : NULL;
		from->failed |= !state->referenced;
		break;
	case 2: {
		const DWORD length = size >= 4 ? *(const DWORD *)bytes : 0;
		if (!length || length > size - 4 || bytes[4 + length - 1]) {
			from->failed = TRUE;
			return;
		}
		state->source = SOURCE_SELECTOR;
		state->referenced = find_parameter(self, (const char *)bytes + 4);
		state->program = load_program(self, bytes + 4 + length, size - 4 - length, FALSE);
		from->failed |= !state->referenced || !state->program;
		break;
	}
	}
}

static void read_techniques(reader *from, effect *self)
{
	self->techniques = list_of(from, self->technique_count, sizeof *self->techniques);
	for (UINT index = 0; !from->failed && index < self->technique_count; ++index) {
		effect_technique *const own = &self->techniques[index];
		memcpy(own->mark, technique_mark, MARK_SIZE);
		own->name = name_at(from, next(from));
		own->annotation_count = next(from);
		own->pass_count = next(from);
		own->annotations = read_annotations(from, own->annotation_count);
		own->passes = list_of(from, own->pass_count, sizeof *own->passes);
		for (UINT at = 0; !from->failed && at < own->pass_count; ++at) {
			effect_pass *const pass = &own->passes[at];
			memcpy(pass->mark, pass_mark, MARK_SIZE);
			pass->name = name_at(from, next(from));
			pass->annotation_count = next(from);
			const UINT count = next(from);
			pass->annotations = read_annotations(from, pass->annotation_count);
			pass->list.states = list_of(from, count, sizeof *pass->list.states);
			pass->list.count = pass->list.states ? count : 0;
			for (UINT each = 0; !from->failed && each < count; ++each) {
				DWORD words[4];
				for (UINT word = 0; word < 4; ++word)
					words[word] = next(from);
				if (!from->failed)
					read_state(from, words, &pass->list.states[each]);
			}
		}
	}
}

HRESULT load_effect(effect *self, effect_pool *pool)
{
	const DWORD *const words = (const DWORD *)self->file;
	if (self->file_size < 24 || (*words & 0xffffff00) != 0xfeff0900 || words[1] > self->file_size - 24)
		return D3DXERR_INVALIDDATA;
	reader from = {self, self->file + 8, words[1], (const DWORD *)(self->file + 8 + words[1]), (const DWORD *)(self->file + (self->file_size & ~3u)), FALSE};
	self->parameter_count = next(&from);
	self->technique_count = next(&from);
	next(&from);
	self->object_count = next(&from);
	self->objects = list_of(&from, self->object_count, sizeof *self->objects);
	self->parameters = list_of(&from, self->parameter_count, sizeof *self->parameters);
	for (UINT index = 0; !from.failed && index < self->parameter_count; ++index) {
		parameter *const own = &self->parameters[index];
		const UINT type = next(&from), value = next(&from);
		own->flags = next(&from);
		own->annotation_count = next(&from);
		const UINT flags = own->flags, count = own->annotation_count;
		read_parameter(&from, own, type, value);
		for (UINT element = 0; own->children && element < (own->elements ? own->elements : own->members); ++element) {
			own->children[element].flags = flags;
			own->children[element].annotation_count = 0;
		}
		own->annotations = read_annotations(&from, count);
	}
	if (!from.failed)
		read_techniques(&from, self);
	const UINT objects = next(&from), resources = next(&from);
	for (UINT index = 0; !from.failed && index < objects; ++index) {
		const UINT id = next(&from), size = next(&from);
		if (from.failed || id >= self->object_count || size > (UINT)((const BYTE *)from.end - (const BYTE *)from.at)) {
			from.failed = TRUE;
			break;
		}
		self->objects[id].data = (const BYTE *)from.at;
		self->objects[id].size = size;
		from.at += (size + 3) / 4;
	}
	for (UINT index = 0; !from.failed && index < resources; ++index)
		read_resource(&from, self);
	if (from.failed)
		return D3DXERR_INVALIDDATA;
	/* The values that are shared stand before the programs that read them are made. */
	if (pool)
		join_pool(self, pool);
	make_all(self, self->parameters, self->parameter_count);
	for (UINT index = 0; index < self->technique_count; ++index) {
		effect_technique *const own = &self->techniques[index];
		make_all(self, own->annotations, own->annotation_count);
		for (UINT at = 0; at < own->pass_count; ++at) {
			make_all(self, own->passes[at].annotations, own->passes[at].annotation_count);
			make_state_objects(self, &own->passes[at].list);
		}
	}
	self->technique = self->techniques;
	return D3D_OK;
}

static void free_list(parameter *list, UINT count)
{
	for (UINT index = 0; list && index < count; ++index)
		free_shape(&list[index]);
	FREE(list);
}

void unload_effect(effect *self)
{
	if (self->pool)
		leave_pool(self);
	for (UINT index = 0; self->techniques && index < self->technique_count; ++index) {
		effect_technique *const own = &self->techniques[index];
		for (UINT at = 0; own->passes && at < own->pass_count; ++at) {
			free_list(own->passes[at].annotations, own->passes[at].annotation_count);
			free_states(&own->passes[at].list);
		}
		if (own->saved)
			IDirect3DStateBlock9_Release(own->saved);
		free_list(own->annotations, own->annotation_count);
		FREE(own->passes);
	}
	FREE(self->techniques);
	free_list(self->parameters, self->parameter_count);
	for (UINT index = 0; self->objects && index < self->object_count; ++index)
		free_program(self->objects[index].program);
	FREE(self->objects);
}
