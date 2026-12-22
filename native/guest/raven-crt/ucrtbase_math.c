/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The rest of the math library: the control and status words of the floating point units, single precision and rounded forms, complex
 * numbers, and the Bessel functions. Included by ucrtbase.c after the parts it takes its helpers from. */

/* ---- the control and status words ---- */

/* The runtime names the bits its own way, the same for both units. */
#define FLOAT_INEXACT 0x01u
#define FLOAT_UNDERFLOW 0x02u
#define FLOAT_OVERFLOW 0x04u
#define FLOAT_ZERO_DIVIDE 0x08u
#define FLOAT_INVALID 0x10u
#define FLOAT_DENORMAL 0x80000u
#define FLOAT_ROUNDING 0x300u
#define FLOAT_PRECISION 0x30000u
#define FLOAT_FLUSH_RESULTS 0x01000000u
#define FLOAT_FLUSH_OPERANDS 0x02000000u
#define FLOAT_EXCEPTIONS (FLOAT_INEXACT | FLOAT_UNDERFLOW | FLOAT_OVERFLOW | FLOAT_ZERO_DIVIDE | FLOAT_INVALID | FLOAT_DENORMAL)

/* The six exceptions in the order both units keep them: invalid, denormal, division by zero, overflow, underflow, inexact. */
static const unsigned float_exceptions[] = {FLOAT_INVALID, FLOAT_DENORMAL, FLOAT_ZERO_DIVIDE, FLOAT_OVERFLOW, FLOAT_UNDERFLOW, FLOAT_INEXACT};

static unsigned float_named(unsigned bits)
{
	unsigned named = 0;
	for (int at = 0; at < 6; ++at)
		named |= bits >> at & 1 ? float_exceptions[at] : 0;
	return named;
}

static unsigned unit_bits(unsigned named)
{
	unsigned bits = 0;
	for (int at = 0; at < 6; ++at)
		bits |= named & float_exceptions[at] ? 1u << at : 0;
	return bits;
}

static unsigned read_sse(void)
{
	unsigned state;
	__asm__ volatile("stmxcsr %0" : "=m"(state));
	return state;
}

static void write_sse(unsigned state) { __asm__ volatile("ldmxcsr %0" : : "m"(state)); }

static unsigned sse_control(void)
{
	const unsigned state = read_sse();
	/* Flush to zero stands apart from the denormal operands read as zero, and the runtime names the pairs of the two. */
	const unsigned flush = state >> 15 & 1, zeros = state >> 6 & 1;
	return float_named(state >> 7 & 0x3f) | (state >> 13 & 3) << 8 | (flush && zeros ? FLOAT_FLUSH_RESULTS : zeros ? FLOAT_FLUSH_OPERANDS :
		flush ? FLOAT_FLUSH_RESULTS | FLOAT_FLUSH_OPERANDS : 0);
}

static void set_sse_control(unsigned value)
{
	const unsigned denormals = value & (FLOAT_FLUSH_RESULTS | FLOAT_FLUSH_OPERANDS);
	unsigned state = read_sse() & ~(0x3fu << 7 | 3u << 13 | 1u << 15 | 1u << 6);
	state |= unit_bits(value) << 7 | (value & FLOAT_ROUNDING) >> 8 << 13;
	state |= denormals & FLOAT_FLUSH_RESULTS ? 1u << 15 : 0;
	state |= denormals == FLOAT_FLUSH_RESULTS || denormals == FLOAT_FLUSH_OPERANDS ? 1u << 6 : 0;
	write_sse(state);
}

#ifdef __i386__
static unsigned x87_control(void)
{
	unsigned short control;
	__asm__ volatile("fnstcw %0" : "=m"(control));
	const unsigned precision = control >> 8 & 3;
	return float_named(control & 0x3f) | (control >> 10 & 3u) << 8 | (precision == 0 ? 0x20000 : precision == 2 ? 0x10000 : 0) | (control >> 12 & 1u) << 18;
}

static void set_x87_control(unsigned value)
{
	const unsigned precision = value & FLOAT_PRECISION;
	const unsigned short control = (unsigned short)(unit_bits(value) | (value & FLOAT_ROUNDING) >> 8 << 10 |
		(precision == 0x20000 ? 0u : precision == 0x10000 ? 2u : 3u) << 8 | (value >> 18 & 1) << 12);
	__asm__ volatile("fldcw %0" : : "m"(control));
}
