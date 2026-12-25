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
