/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What a shader or an expression of an effect takes from the parameters. What a shader computes from constants alone the compiler moves into a
 * program of its own, that the processor runs before the shader is used; an expression in a state is such a program too. */
#include "effect.h"

/* Registers that a parameter fills: `map` tells for each number of them where in the parameter it lies, plus one, or 0 for none. */
typedef struct {
	const parameter *source;
	D3DXREGISTER_SET set;
	UINT first, count;
	UINT *map;
} upload;

/* The tables of registers, by the numbers the code has for them. The numbers of all are kept as doubles, four for each register. */
enum { TABLE_NONE, TABLE_LITERAL, TABLE_CONSTANT, TABLE_INPUT, TABLE_FLOATS, TABLE_BOOLS, TABLE_INTEGERS, TABLE_TEMPORARY, TABLE_COUNT };

typedef struct {
	UINT table, offset, index_table, index_offset;
} operand;

typedef struct {
	WORD code;
	BYTE width, inputs;
	BOOL scalar;                      /* the first input is one number for all */
	operand in[8], out;
} instruction;

typedef struct {
	const parameter *source;
	UINT stage;
} sampler_use;

struct program {
	upload *uploads, *inputs;
	UINT upload_count, input_count;
	sampler_use *samplers;
	UINT sampler_count;
	instruction *code;
	UINT code_count;
	double *tables[TABLE_COUNT];
	UINT sizes[TABLE_COUNT];          /* in registers */
	struct {
		D3DXREGISTER_SET set;
		UINT index;
	} *outputs;
	UINT output_count;
	ULONG64 evaluated;
};

static void free_uploads(upload *list, UINT count)
{
	for (UINT index = 0; list && index < count; ++index)
		FREE(list[index].map);
	FREE(list);
}

void free_program(struct program *own)
{
	if (!own)
		return;
	free_uploads(own->uploads, own->upload_count);
	free_uploads(own->inputs, own->input_count);
	for (UINT table = 0; table < TABLE_COUNT; ++table)
		FREE(own->tables[table]);
	FREE(own->samplers);
	FREE(own->outputs);
	FREE(own->code);
	FREE(own);
}

/* The comments stand right after the version. */
static const DWORD *find_comment(const DWORD *code, UINT words, DWORD tag, UINT *size)
{
	UINT at = 1;
	while (at + 1 < words && (code[at] & 0xffff) == 0xfffe) {
		const UINT length = code[at] >> 16 & 0x7fff;
		if (length > words - at - 1)
			return NULL;
		if (length && code[at + 1] == tag) {
			*size = length - 1;
			return code + at + 2;
		}
		at += 1 + length;
	}
	return NULL;
}

static BOOL is_skipped(const effect *self, const char *name)
{
	for (UINT index = 0; index < self->skipped_count; ++index)
		if (!strcmp(self->skipped[index], name))
			return TRUE;
	return FALSE;
}
