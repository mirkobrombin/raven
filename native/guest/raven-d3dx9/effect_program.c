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

static void add_output(struct program *own, const operand *to, UINT width)
{
	const D3DXREGISTER_SET set = to->table == TABLE_FLOATS ? D3DXRS_FLOAT4 : to->table == TABLE_BOOLS ? D3DXRS_BOOL : D3DXRS_INT4;
	if (to->table < TABLE_FLOATS || to->table > TABLE_INTEGERS)
		return;
	for (UINT index = to->offset / 4; index <= (to->offset + width - 1) / 4; ++index) {
		UINT at = 0;
		while (at < own->output_count && (own->outputs[at].set < set || (own->outputs[at].set == set && own->outputs[at].index < index)))
			++at;
		if (at < own->output_count && own->outputs[at].set == set && own->outputs[at].index == index)
			continue;
		memmove(&own->outputs[at + 1], &own->outputs[at], (own->output_count++ - at) * sizeof *own->outputs);
		own->outputs[at].set = set;
		own->outputs[at].index = index;
	}
}

static HRESULT read_code(const effect *self, const DWORD *code, UINT size, struct program *own)
{
	UINT literal_words = 0, table_words = 0, code_words = 0;
	const DWORD *const literals = find_comment(code, size, MAKEFOURCC('C', 'L', 'I', 'T'), &literal_words);
	const DWORD *const table = find_comment(code, size, TABLE_TAG, &table_words);
	const DWORD *const body = find_comment(code, size, MAKEFOURCC('F', 'X', 'L', 'C'), &code_words);
	if (!body)
		return D3D_OK;
	HRESULT result = table ? read_uploads(self, table, table_words, FALSE, NULL, &own->inputs, &own->input_count) : D3D_OK;
	words from = {body, body + code_words, FALSE};
	const UINT count = next(&from);
	if (FAILED(result))
		return result;
	if (count > code_words)
		return D3DXERR_INVALIDDATA;
	own->code = ALLOC(MAX(count, 1) * sizeof *own->code);
	own->outputs = ALLOC((count * 4 + 1) * sizeof *own->outputs);
	if (!own->code || !own->outputs)
		return E_OUTOFMEMORY;
	for (UINT index = 0; !from.failed && index < count; ++index) {
		instruction *const each = &own->code[own->code_count++];
		const DWORD head = next(&from), inputs = next(&from);
		each->code = head >> 20 & 0x7ff;
		each->scalar = head >> 31;
		each->width = head & 0xffff;
		each->inputs = inputs;
		if (inputs > COUNT(each->in) || !(head & 0xffff) || (head & 0xffff) > 4)
			return D3DXERR_INVALIDDATA;
		const UINT narrow = each->code == OP_DOT || each->code == OP_DOT_SWIZZLED;
		for (UINT input = 0; input < inputs; ++input) {
			const operand *const in = &each->in[input];
			each->in[input] = read_operand(&from);
			need(own, in->index_table, in->index_offset);
			/* A place that moves is held to the table when the program runs. */
			if (!in->index_table)
				need(own, in->table, in->offset + (each->code == OP_DOT_SWIZZLED || (each->scalar && !input) ? 0 : each->width - 1));
		}
		each->out = read_operand(&from);
		if (from.failed || each->out.index_table || each->out.table == TABLE_LITERAL)
			return D3DXERR_INVALIDDATA;
		need(own, each->out.table, each->out.offset + (narrow ? 0 : each->width - 1));
		add_output(own, &each->out, narrow ? 1 : each->width);
	}
	if (from.failed)
		return D3DXERR_INVALIDDATA;
	for (UINT index = 0; index < own->input_count; ++index) {
		const upload *const in = &own->inputs[index];
		need(own, in->set == D3DXRS_FLOAT4 ? TABLE_CONSTANT : in->set == D3DXRS_BOOL ? TABLE_BOOLS : TABLE_INTEGERS, (in->first + in->count) * 4 - 1);
	}
	const UINT literal_count = literals && literal_words ? MIN(*literals, (literal_words - 1) / 2) : 0;
	own->sizes[TABLE_LITERAL] = MAX(own->sizes[TABLE_LITERAL], (literal_count + 3) / 4);
	for (UINT index = 0; index < TABLE_COUNT; ++index)
		if (own->sizes[index] && !(own->tables[index] = ALLOC(own->sizes[index] * 4 * sizeof(double))))
			return E_OUTOFMEMORY;
	if (literal_count)
		memcpy(own->tables[TABLE_LITERAL], literals + 1, literal_count * sizeof(double));
	return D3D_OK;
}

struct program *load_program(const effect *self, const BYTE *bytes, UINT size, BOOL shader)
{
	const DWORD *const code = (const DWORD *)bytes;
	const UINT count = size / 4;
	UINT length;
	struct program *const own = count ? ALLOC(sizeof *own) : NULL;
	HRESULT result = D3D_OK;
	if (!own)
		return NULL;
	if (shader) {
		const DWORD *const table = find_comment(code, count, TABLE_TAG, &length);
		if (table)
			result = read_uploads(self, table, length, *code >> 16 == 0xfffe, own, &own->uploads, &own->upload_count);
		const DWORD *const before = find_comment(code, count, MAKEFOURCC('P', 'R', 'E', 'S'), &length);
		if (before && SUCCEEDED(result))
			result = read_code(self, before, length, own);
	} else {
		result = read_code(self, code, count, own);
	}
	if (FAILED(result)) {
		free_program(own);
		return NULL;
	}
	return own;
}

/* ---- running one ---- */

static scalar number_of(const parameter *source, UINT place, D3DXPARAMETER_TYPE as)
{
	scalar value;
	D3DXPARAMETER_TYPE type = source->type;
	value.bits = ((const DWORD *)source->data)[place];
	/* The members of a structure are each of their own type. */
	for (const parameter *at = source; at->children && at->type == D3DXPT_VOID;) {
		const UINT count = at->elements ? at->elements : at->members;
		UINT index = 0;
		while (index + 1 < count && place >= at->children[index].bytes / 4)
			place -= at->children[index++].bytes / 4;
		at = &at->children[index];
		type = at->type;
	}
	return convert_scalar(value, type, as);
}

static BOOL list_changed(const upload *list, UINT count, ULONG64 since)
{
	for (UINT index = 0; index < count; ++index)
		if (list[index].source->top->block->changed > since)
			return TRUE;
	return FALSE;
}

BOOL program_changed(const struct program *own, ULONG64 since)
{
	return own && list_changed(own->inputs, own->input_count, since);
}

BOOL program_uses(const struct program *own, const parameter *wanted)
{
	if (!own)
		return FALSE;
	for (UINT index = 0; index < own->input_count; ++index)
		if (own->inputs[index].source == wanted)
			return TRUE;
	for (UINT index = 0; index < own->upload_count; ++index)
		if (own->uploads[index].source == wanted)
			return TRUE;
	for (UINT index = 0; index < own->sampler_count; ++index) {
		const parameter *const sampler = own->samplers[index].source;
		if (sampler->top == wanted)
			return TRUE;
		for (UINT state = 0; sampler->sampler && state < sampler->sampler->count; ++state)
			if (sampler->sampler->states[state].referenced == wanted || program_uses(sampler->sampler->states[state].program, wanted))
				return TRUE;
	}
	return FALSE;
}
