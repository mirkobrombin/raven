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
