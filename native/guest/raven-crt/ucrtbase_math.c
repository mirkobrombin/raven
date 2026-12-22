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

OWN(int, __control87_2)(unsigned value, unsigned mask, unsigned *x87, unsigned *sse)
{
	if (x87) {
		*x87 = (x87_control() & ~mask) | (value & mask);
		if (mask)
			set_x87_control(*x87);
	}
	if (sse) {
		*sse = (sse_control() & ~mask) | (value & mask);
		if (mask)
			set_sse_control(*sse);
	}
	return 1;
}
#endif

/* 32-bit programs compute in both units, which are set together; 64-bit ones in the SSE unit, which has no precision to choose. */
OWN(unsigned, _control87)(unsigned value, unsigned mask)
{
#ifdef __i386__
	unsigned x87, sse;
	raven_crt___control87_2(value, mask, &x87, &sse);
	return x87 | (sse & (FLOAT_FLUSH_RESULTS | FLOAT_FLUSH_OPERANDS)) | ((x87 ^ sse) & (FLOAT_EXCEPTIONS | FLOAT_ROUNDING) ? 0x80000000u : 0);
#else
	mask &= ~(FLOAT_PRECISION | 0x40000u);
	const unsigned changed = (sse_control() & ~mask) | (value & mask);
	if (mask)
		set_sse_control(changed);
	return changed;
#endif
}

/* The same without the denormal exception, which this form never changes. */
OWN(unsigned, _controlfp)(unsigned value, unsigned mask) { return raven_crt__control87(value, mask & ~FLOAT_DENORMAL); }
OWN(void, _set_controlfp)(unsigned value, unsigned mask) { raven_crt__controlfp(value, mask); }
OWN(int, _controlfp_s)(unsigned *current, unsigned value, unsigned mask)
{
	const unsigned known = FLOAT_EXCEPTIONS | FLOAT_ROUNDING | FLOAT_PRECISION | 0x40000u | FLOAT_FLUSH_RESULTS | FLOAT_FLUSH_OPERANDS;
	if (value & mask & ~known) {
		if (current)
			*current = raven_crt__controlfp(0, 0);
		set_errno(22);
		return 22;
	}
	const unsigned now = raven_crt__controlfp(value, mask);
	if (current)
		*current = now;
	return 0;
}

static unsigned x87_status(void)
{
	unsigned short status;
	__asm__ volatile("fnstsw %0" : "=m"(status));
	return float_named(status & 0x3f);
}

OWN(unsigned, _statusfp)(void)
{
	const unsigned status = float_named(read_sse() & 0x3f);
#ifdef __i386__
	return status | x87_status();
#else
	return status;
#endif
}

/* The flags raised so far, which reading them this way clears. */
OWN(unsigned, _clearfp)(void)
{
	const unsigned raised = raven_crt__statusfp();
	__asm__ volatile("fnclex");
	write_sse(read_sse() & ~0x3fu);
	return raised;
}

#ifdef __i386__
OWN(void, _statusfp2)(unsigned *x87, unsigned *sse)
{
	if (x87)
		*x87 = x87_status();
	if (sse)
		*sse = float_named(read_sse() & 0x3f);
}
#endif

/* ---- the environment of C99 ---- */

/* What fegetenv stores is the runtime's own; the mark tells it from the default environment programs carry as a constant, which has the
 * layout of Microsoft's runtime and always means the default. */
#define ENVIRONMENT_MARK 0x08000000u
typedef struct { unsigned control, status; } FloatEnvironment;

/* The exceptions of C99, in the order of the headers: inexact 1, underflow 2, overflow 4, division by zero 8, invalid 16. */
#define FLOAT_STANDARD 0x1f

OWN(int, fetestexcept)(int flags) { return (int)(raven_crt__statusfp() & (unsigned)flags & FLOAT_STANDARD); }
