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
