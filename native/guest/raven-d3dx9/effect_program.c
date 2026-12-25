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

/* The constants of a table that parameters of the same names fill. `own` takes the samplers, when it is a shader's table. */
static HRESULT read_uploads(const effect *self, const DWORD *data, UINT words, BOOL vertex, struct program *own, upload **list, UINT *count)
{
	ID3DXConstantTable *table;
	D3DXCONSTANTTABLE_DESC desc;
	HRESULT result = read_table(data, words * 4, &table);
	if (FAILED(result))
		return result;
	ID3DXConstantTable_GetDesc(table, &desc);
	*list = ALLOC(MAX(desc.Constants, 1) * sizeof **list);
	for (UINT index = 0; *list && index < desc.Constants; ++index) {
		const D3DXHANDLE handle = ID3DXConstantTable_GetConstant(table, NULL, index);
		D3DXCONSTANT_DESC constant;
		UINT one = 1;
		ID3DXConstantTable_GetConstantDesc(table, handle, &constant, &one);
		const parameter *const source = child_named(self->parameters, self->parameter_count, constant.Name);
		if (!source || (own && is_skipped(self, constant.Name)))
			continue;
		if (constant.RegisterSet == D3DXRS_SAMPLER) {
			if (!own || !is_sampler(source->type))
				continue;
			sampler_use *const grown = grow(own->samplers, (own->sampler_count + constant.RegisterCount) * sizeof *grown);
			if (!grown)
				continue;
			own->samplers = grown;
			for (UINT each = 0; each < constant.RegisterCount && each < MAX(source->elements, 1); ++each) {
				sampler_use *const use = &grown[own->sampler_count++];
				use->source = source->elements ? &source->children[each] : source;
				use->stage = constant.RegisterIndex + each + (vertex ? D3DVERTEXTEXTURESAMPLER0 : 0);
			}
		} else if (source->class != D3DXPC_OBJECT && constant.RegisterCount) {
			const UINT width = constant.RegisterSet == D3DXRS_BOOL ? 1 : 4, numbers = constant.RegisterCount * width;
			upload *const entry = &(*list)[*count];
			entry->map = ALLOC(numbers * sizeof *entry->map);
			if (!entry->map)
				continue;
			entry->source = source;
			entry->set = constant.RegisterSet;
			entry->first = constant.RegisterIndex;
			entry->count = constant.RegisterCount;
			map_constant(table, handle, entry->map);
			/* A table may say more of a constant than the parameter has. */
			for (UINT number = 0; number < numbers; ++number)
				if (entry->map[number] > source->bytes / 4)
					entry->map[number] = 0;
			++*count;
		}
	}
	ID3DXConstantTable_Release(table);
	return *list ? D3D_OK : E_OUTOFMEMORY;
}

/* ---- reading a program ---- */

typedef struct {
	const DWORD *at, *end;
	BOOL failed;
} words;

static DWORD next(words *from)
{
	if (from->at < from->end)
		return *from->at++;
	from->failed = TRUE;
	return 0;
}

static operand read_operand(words *from)
{
	operand own = {0};
	const DWORD relative = next(from);
	if (relative) {
		from->failed |= relative != 1;
		own.index_table = next(from);
		own.index_offset = next(from);
		from->failed |= own.index_table == TABLE_NONE || own.index_table >= TABLE_COUNT;
	}
	own.table = next(from);
	own.offset = next(from);
	from->failed |= own.table == TABLE_NONE || own.table >= TABLE_COUNT || own.offset > 1 << 20 || own.index_offset > 1 << 20;
	return own;
}

/* How many numbers an instruction takes, by its number's high part, and whether it makes one number of all. */
enum { OP_DOT = 0x500, OP_DOT_SWIZZLED = 0x70e };

static void need(struct program *own, UINT table, UINT offset)
{
	if (table < TABLE_COUNT)
		own->sizes[table] = MAX(own->sizes[table], offset / 4 + 1);
}
