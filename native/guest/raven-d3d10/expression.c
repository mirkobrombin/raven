/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Values that effects compute when a pass is applied: small programs over registers of four numbers, with their constants and the variables
 * they read beside them. */
#include "effect.h"
#include <math.h>

/* The toolchain's own square root reports what is no number through this; nobody asks here. */
void __mingw_raise_matherr(int kind, const char *name, double first, double second, double result)
{
}

enum table { TABLE_CONSTANTS = 1, TABLE_INPUTS = 2, TABLE_OUTPUT = 4, TABLE_TEMPORARIES = 7, TABLES };
enum { OPERANDS = 4, LANES = 4, OUTPUTS = 4, TEMPORARIES = 1024 };

/* A place in a table, in numbers; an indexed one moves by as many registers as the number at another place says. */
typedef struct {
	BOOL indexed;
	UINT table, at, index_table, index_at;
} operand;

typedef struct {
	UINT operation, lanes, operand_count;
	BOOL first_alone;          /* the first operand is one number for every lane */
	operand operands[OPERANDS];
} instruction;

typedef struct {
	variable *variable;
	UINT at, count;            /* in numbers */
} input;

struct expression {
	instruction *instructions;
	UINT instruction_count, constant_count, input_count, value_count, temporary_count;
	UINT *constants, *values, *temporaries, output[OUTPUTS];
	enum number kinds[OUTPUTS];
	input *inputs;
};

enum operation {
	OP_MOVE = 0x100, OP_NEGATE, OP_RECIPROCAL = 0x103, OP_FRACTION, OP_POWER, OP_LOGARITHM, OP_RECIPROCAL_ROOT, OP_SINE, OP_COSINE, OP_ARCSINE, OP_ARCCOSINE,
	OP_ARCTANGENT, OP_ROOT = 0x112, OP_WHOLE_NEGATE = 0x120, OP_NOT, OP_INT_TO_FLOAT = 0x130, OP_UINT_TO_FLOAT, OP_FLOAT_TO_INT, OP_FLOAT_TO_UINT,
	OP_BOOL_TO_FLOAT, OP_BOOL_TO_INT, OP_INT_TO_BOOL, OP_FLOAT_TO_BOOL, OP_ROUND, OP_FLOOR, OP_CEILING, OP_TRUNCATE,
	OP_LEAST = 0x200, OP_MOST, OP_ADD = 0x204, OP_MULTIPLY, OP_ARCTANGENT2, OP_DIVIDE = 0x208, OP_LESS = 0x20a, OP_NOT_LESS, OP_EQUAL, OP_NOT_EQUAL,
	OP_INT_LESS = 0x210, OP_INT_NOT_LESS, OP_INT_EQUAL, OP_INT_NOT_EQUAL, OP_UINT_NOT_LESS, OP_UINT_LESS, OP_INT_ADD, OP_INT_MULTIPLY = 0x219, OP_UINT_DIVIDE,
	OP_UINT_REMAINDER, OP_INT_LEAST = 0x21d, OP_INT_MOST, OP_UINT_LEAST, OP_UINT_MOST, OP_AND = 0x230, OP_OR, OP_XOR = 0x233, OP_SHIFT_LEFT, OP_SHIFT_RIGHT,
	OP_UINT_SHIFT_RIGHT, OP_CHOOSE = 0x301, OP_DOT = 0x500
};

typedef union {
	UINT bits;
	int whole;
	float value;
} number_bits;

/* What is true is one here, and not all ones as in a shader: programs turn it into a number as it is. */
static UINT truth(BOOL value)
{
	return value != 0;
}

static float to_even(float value)
{
	const float low = floorf(value), rest = value - low;
	return rest < 0.5f || (rest == 0.5f && fmodf(low, 2) == 0) ? low : low + 1;
}

/* The operations that make a lane of each operand into one of the result. False for one that is not known. */
static BOOL compute(UINT operation, number_bits a, number_bits b, number_bits c, number_bits *out)
{
	switch (operation) {
	case OP_MOVE: *out = a; break;
	case OP_NEGATE: out->value = -a.value; break;
	case OP_RECIPROCAL: out->value = 1 / a.value; break;
	case OP_FRACTION: out->value = a.value - floorf(a.value); break;
	case OP_POWER: out->value = powf(2, a.value); break;
	case OP_LOGARITHM: out->value = logf(fabsf(a.value)) / (float)M_LN2; break;
	case OP_RECIPROCAL_ROOT: out->value = 1 / sqrtf(fabsf(a.value)); break;
	case OP_SINE: out->value = sinf(a.value); break;
	case OP_COSINE: out->value = cosf(a.value); break;
	case OP_ARCSINE: out->value = asinf(a.value); break;
	case OP_ARCCOSINE: out->value = acosf(a.value); break;
	case OP_ARCTANGENT: out->value = atanf(a.value); break;
	case OP_ROOT: out->value = sqrtf(a.value); break;
	case OP_WHOLE_NEGATE: out->bits = 0 - a.bits; break;
	case OP_NOT: out->bits = ~a.bits; break;
	case OP_INT_TO_FLOAT: out->value = (float)a.whole; break;
	case OP_UINT_TO_FLOAT: out->value = (float)a.bits; break;
	case OP_FLOAT_TO_INT: case OP_FLOAT_TO_UINT: out->bits = convert_number(a.bits, NUMBER_FLOAT, NUMBER_INT); break;
	case OP_BOOL_TO_FLOAT: out->value = a.bits ? 1 : 0; break;
	case OP_BOOL_TO_INT: out->bits = a.bits != 0; break;
	case OP_INT_TO_BOOL: out->bits = truth(a.bits != 0); break;
	case OP_FLOAT_TO_BOOL: out->bits = truth(a.value != 0); break;
	case OP_ROUND: out->value = to_even(a.value); break;
	case OP_FLOOR: out->value = floorf(a.value); break;
	case OP_CEILING: out->value = ceilf(a.value); break;
	case OP_TRUNCATE: out->value = truncf(a.value); break;
	case OP_LEAST: out->value = MIN(a.value, b.value); break;
	case OP_MOST: out->value = MAX(a.value, b.value); break;
	case OP_ADD: out->value = a.value + b.value; break;
	case OP_MULTIPLY: out->value = a.value * b.value; break;
	case OP_ARCTANGENT2: out->value = atan2f(a.value, b.value); break;
	case OP_DIVIDE: out->value = a.value / b.value; break;
	case OP_LESS: out->bits = truth(a.value < b.value); break;
	case OP_NOT_LESS: out->bits = truth(a.value >= b.value); break;
	case OP_EQUAL: out->bits = truth(a.value == b.value); break;
	case OP_NOT_EQUAL: out->bits = truth(a.value != b.value); break;
	case OP_INT_LESS: out->bits = truth(a.whole < b.whole); break;
	case OP_INT_NOT_LESS: out->bits = truth(a.whole >= b.whole); break;
	case OP_INT_EQUAL: out->bits = truth(a.bits == b.bits); break;
	case OP_INT_NOT_EQUAL: out->bits = truth(a.bits != b.bits); break;
	case OP_UINT_LESS: out->bits = truth(a.bits < b.bits); break;
	case OP_UINT_NOT_LESS: out->bits = truth(a.bits >= b.bits); break;
	case OP_INT_ADD: out->bits = a.bits + b.bits; break;
	case OP_INT_MULTIPLY: out->bits = a.bits * b.bits; break;
	/* As shaders do: all ones from a division by nothing. */
	case OP_UINT_DIVIDE: out->bits = b.bits ? a.bits / b.bits : ~0u; break;
	case OP_UINT_REMAINDER: out->bits = b.bits ? a.bits % b.bits : ~0u; break;
	case OP_INT_LEAST: out->whole = MIN(a.whole, b.whole); break;
	case OP_INT_MOST: out->whole = MAX(a.whole, b.whole); break;
	case OP_UINT_LEAST: out->bits = MIN(a.bits, b.bits); break;
	case OP_UINT_MOST: out->bits = MAX(a.bits, b.bits); break;
	case OP_AND: out->bits = a.bits & b.bits; break;
	case OP_OR: out->bits = a.bits | b.bits; break;
	case OP_XOR: out->bits = a.bits ^ b.bits; break;
	case OP_SHIFT_LEFT: out->bits = a.bits << (b.bits & 31); break;
	case OP_SHIFT_RIGHT: out->whole = a.whole >> (b.bits & 31); break;
	case OP_UINT_SHIFT_RIGHT: out->bits = a.bits >> (b.bits & 31); break;
	case OP_CHOOSE: *out = a.bits ? b : c; break;
	default: return FALSE;
	}
	return TRUE;
}

static enum number kind_made(UINT operation)
{
	if (operation == OP_INT_TO_FLOAT || operation == OP_UINT_TO_FLOAT || operation == OP_BOOL_TO_FLOAT || (operation >= OP_ROUND && operation <= OP_TRUNCATE) ||
		(operation >= OP_NEGATE && operation <= OP_ROOT) || (operation >= OP_LEAST && operation <= OP_DIVIDE) || operation == OP_DOT)
		return NUMBER_FLOAT;
	return operation == OP_FLOAT_TO_UINT || (operation >= OP_UINT_DIVIDE && operation <= OP_UINT_REMAINDER) ? NUMBER_UINT : NUMBER_INT;
}

/* ---- reading ---- */

static UINT word_at(const BYTE *part, UINT index)
{
	UINT value;
	memcpy(&value, part + index * sizeof value, sizeof value);
	return value;
}

/* The variables an expression reads, from the table that names them and the registers they are given. */
static BOOL read_inputs(effect *of, expression *self, const BYTE *part, UINT size)
{
	enum { COUNT_WORD = 3, FIRST_WORD, HEADER = 28, ENTRY = 20, FLOATS = 2 };
	if (size < HEADER)
		return FALSE;
	const UINT count = word_at(part, COUNT_WORD), first = word_at(part, FIRST_WORD);
	if (first > size || count > (size - first) / ENTRY)
		return FALSE;
	self->inputs = keep(of, count * sizeof *self->inputs);
	if (count && !self->inputs)
		return FALSE;
	for (UINT index = 0; index < count; ++index) {
		UINT name, element;
		WORD places[3];
		memcpy(&name, part + first + index * ENTRY, sizeof name);
		memcpy(places, part + first + index * ENTRY + sizeof name, sizeof places);
		if (places[0] != FLOATS || name >= size || !memchr(part + name, 0, size - name))
			return FALSE;
		input *const own = &self->inputs[self->input_count++];
		own->variable = effect_variable(of, (const char *)part + name, FALSE, &element);
		own->at = places[1] * LANES;
		own->count = places[2] * LANES;
		if (!own->variable || !own->variable->bytes)
			return FALSE;
		self->value_count = MAX(self->value_count, own->at + own->count);
	}
	return TRUE;
}

static BOOL place_fits(const expression *self, UINT table, UINT at, UINT count, BOOL written)
{
	const UINT room = table == TABLE_CONSTANTS ? self->constant_count : table == TABLE_INPUTS ? self->value_count : table == TABLE_OUTPUT ? OUTPUTS :
		table == TABLE_TEMPORARIES ? TEMPORARIES : 0;
	return at < room && count <= room - at && (!written || table == TABLE_OUTPUT || table == TABLE_TEMPORARIES);
}

static BOOL read_instructions(effect *of, expression *self, const BYTE *part, UINT size)
{
	const UINT words = size / sizeof(UINT), count = words ? word_at(part, 0) : 0;
	UINT at = 1;
	if (count > words)
		return FALSE;
	self->instructions = keep(of, count * sizeof *self->instructions);
	if (count && !self->instructions)
		return FALSE;
	for (; self->instruction_count < count; ++self->instruction_count) {
		instruction *const own = &self->instructions[self->instruction_count];
		if (words - at < 2)
			return FALSE;
		const UINT code = word_at(part, at++);
		own->operand_count = word_at(part, at++) + 1;
		own->operation = code >> 20 & 0x7ff;
		own->first_alone = code >> 31;
		own->lanes = code & 0xffff;
		if (own->operand_count > OPERANDS || !own->lanes || own->lanes > LANES)
			return FALSE;
		for (UINT index = 0; index < own->operand_count; ++index) {
			operand *const place = &own->operands[index];
			const BOOL written = index == own->operand_count - 1;
			if (words - at < 3)
				return FALSE;
			place->indexed = word_at(part, at++) != 0;
			if (place->indexed) {
				if (words - at < 4 || written)
					return FALSE;
				place->index_table = word_at(part, at++);
				place->index_at = word_at(part, at++);
				if (!place_fits(self, place->index_table, place->index_at, 1, FALSE))
					return FALSE;
			}
			place->table = word_at(part, at++);
			place->at = word_at(part, at++);
			const UINT lanes = (index == 0 && own->first_alone) || (written && own->operation == OP_DOT) ? 1 : own->lanes;
			if (!place_fits(self, place->table, place->at, lanes, written))
				return FALSE;
			if (place->table == TABLE_TEMPORARIES)
				self->temporary_count = MAX(self->temporary_count, place->at + LANES);
		}
		const number_bits none = {0};
		number_bits ignored;
		if (own->operation != OP_DOT && !compute(own->operation, none, none, none, &ignored))
			return FALSE;
	}
	return TRUE;
}

/* What kind of number each place of the output is given. */
static enum number kind_at(const expression *self, UINT before, UINT table, UINT at)
{
	if (table == TABLE_INPUTS)
		for (UINT index = 0; index < self->input_count; ++index)
			if (at >= self->inputs[index].at && at < self->inputs[index].at + self->inputs[index].count)
				return number_of(self->inputs[index].variable->type->kind);
	while (before--) {
		const instruction *const own = &self->instructions[before];
		const operand *const to = &own->operands[own->operand_count - 1];
		const UINT lanes = own->operation == OP_DOT ? 1 : own->lanes;
		if (to->table != table || at < to->at || at >= to->at + lanes)
			continue;
		if (own->operation == OP_MOVE || own->operation == OP_CHOOSE) {
			const operand *const from = &own->operands[own->operand_count - 2];
			return kind_at(self, before, from->table, from->at + at - to->at);
		}
		return kind_made(own->operation);
	}
	return table == TABLE_CONSTANTS ? NUMBER_FLOAT : NUMBER_INT;
}

expression *expression_open(effect *of, const BYTE *code, UINT size)
{
	UINT length;
	expression *const self = keep(of, sizeof *self);
	if (!self)
		return NULL;
	const BYTE *part = find_part(code, size, "CTAB", &length);
	if (part && !read_inputs(of, self, part, length))
		return NULL;
	part = find_part(code, size, "CLI4", &length);
	if (part && length >= sizeof(UINT)) {
		self->constant_count = MIN(word_at(part, 0), length / sizeof(UINT) - 1);
		self->constants = keep(of, self->constant_count * sizeof(UINT));
		if (self->constant_count && !self->constants)
			return NULL;
		if (self->constant_count)
			memcpy(self->constants, part + sizeof(UINT), self->constant_count * sizeof(UINT));
	}
	part = find_part(code, size, "FXLC", &length);
	if (!part || !read_instructions(of, self, part, length))
		return NULL;
	self->values = keep(of, self->value_count * sizeof(UINT));
	self->temporaries = keep(of, self->temporary_count * sizeof(UINT));
	if ((self->value_count && !self->values) || (self->temporary_count && !self->temporaries))
		return NULL;
	for (UINT index = 0; index < OUTPUTS; ++index)
		self->kinds[index] = kind_at(self, self->instruction_count, TABLE_OUTPUT, index);
	return self;
}

/* ---- running ---- */

static UINT *place_of(expression *self, const operand *own, UINT *room)
{
	UINT *const tables[TABLES + 1] = {[TABLE_CONSTANTS] = self->constants, [TABLE_INPUTS] = self->values, [TABLE_OUTPUT] = self->output,
		[TABLE_TEMPORARIES] = self->temporaries};
	const UINT rooms[TABLES + 1] = {[TABLE_CONSTANTS] = self->constant_count, [TABLE_INPUTS] = self->value_count, [TABLE_OUTPUT] = OUTPUTS,
		[TABLE_TEMPORARIES] = self->temporary_count};
	const UINT moved = own->indexed ? tables[own->index_table][own->index_at] * LANES : 0;
	*room = rooms[own->table];
	return *room > own->at && moved < *room - own->at ? (*room -= own->at + moved, tables[own->table] + own->at + moved) : (*room = 0, NULL);
}

static void run_instruction(expression *self, const instruction *own)
{
	number_bits in[OPERANDS][LANES] = {0}, result[LANES] = {0};
	const UINT inputs = own->operand_count - 1;
	UINT room;
	/* Everything is read before anything is written, as the two may be the same place. */
	for (UINT index = 0; index < inputs; ++index) {
		const UINT *const from = place_of(self, &own->operands[index], &room);
		for (UINT lane = 0; lane < own->lanes; ++lane) {
			const UINT at = index == 0 && own->first_alone ? 0 : lane;
			in[index][lane].bits = at < room ? from[at] : 0;
		}
	}
	UINT lanes = own->lanes;
	if (own->operation == OP_DOT) {
		for (UINT lane = 0; lane < own->lanes; ++lane)
			result[0].value += in[0][lane].value * in[1][lane].value;
		lanes = 1;
	} else {
		for (UINT lane = 0; lane < lanes; ++lane)
			compute(own->operation, in[0][lane], in[1][lane], in[2][lane], &result[lane]);
	}
	UINT *const to = place_of(self, &own->operands[inputs], &room);
	for (UINT lane = 0; lane < lanes && lane < room; ++lane)
		to[lane] = result[lane].bits;
}

HRESULT expression_run(expression *self, UINT *out, UINT count, enum number kind)
{
	for (UINT index = 0; index < self->input_count; ++index) {
		const input *const own = &self->inputs[index];
		memcpy(self->values + own->at, own->variable->bytes, MIN(own->count * sizeof(UINT), own->variable->type->unpacked));
	}
	for (UINT index = 0; index < self->instruction_count; ++index)
		run_instruction(self, &self->instructions[index]);
	for (UINT index = 0; index < count; ++index)
		out[index] = index < OUTPUTS ? convert_number(self->output[index], self->kinds[index], kind) : 0;
	return S_OK;
}
