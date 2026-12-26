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
	unsigned short status;
	/* What this runtime computed in this unit may have left the mark of an exception, which would arrive as soon as it is no longer masked;
	 * Windows' computes in the other unit, where only new ones do. */
	__asm__ volatile("fnstsw %0" : "=m"(status));
	if (status & ~control & 0x3f)
		__asm__ volatile("fnclex");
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
		return refuse(22);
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

OWN(int, fegetenv)(FloatEnvironment *out)
{
	out->control = raven_crt__control87(0, 0) | ENVIRONMENT_MARK;
	out->status = raven_crt__statusfp();
	return 0;
}

static void raise_flags(unsigned named)
{
	const unsigned state = read_sse();
	write_sse((state & ~0x3fu) | unit_bits(named));
}

OWN(int, fesetenv)(const FloatEnvironment *from)
{
	_fpreset();
	if (from->control & ENVIRONMENT_MARK) {
		raven_crt__control87(from->control, 0x030f031fu | FLOAT_DENORMAL);
		raise_flags(from->status);
	}
	return 0;
}

OWN(int, feholdexcept)(FloatEnvironment *out)
{
	raven_crt_fegetenv(out);
	raven_crt__clearfp();
	raven_crt__control87(FLOAT_EXCEPTIONS, FLOAT_EXCEPTIONS);
	return 0;
}

OWN(int, feclearexcept)(int flags)
{
	const unsigned kept = raven_crt__statusfp() & ~((unsigned)flags & FLOAT_STANDARD);
	__asm__ volatile("fnclex");
	raise_flags(kept);
	return 0;
}

OWN(int, fegetexceptflag)(unsigned long *out, int flags) { *out = (unsigned long)raven_crt_fetestexcept(flags); return 0; }
OWN(int, fesetexceptflag)(const unsigned long *from, int flags)
{
	const unsigned kept = raven_crt__statusfp() & ~((unsigned)flags & FLOAT_STANDARD);
	__asm__ volatile("fnclex");
	raise_flags(kept | (unsigned)(*from & (unsigned long)flags & FLOAT_STANDARD));
	return 0;
}

/* ---- single precision, and forms by another name ---- */

OWN(float, erff)(float x) { return (float)erf(x); }
OWN(float, erfcf)(float x) { return (float)erfc(x); }
OWN(float, tgammaf)(float x) { return (float)tgamma(x); }
OWN(float, _logbf)(float x) { return (float)_logb(x); }
OWN(double, _scalb)(double x, long exponent) { return ldexp(x, (int)exponent); }
OWN(float, _scalbf)(float x, long exponent) { return (float)ldexp(x, (int)exponent); }
OWN(float, nexttowardf)(float x, double y)
{
	return (double)x == y ? (float)y : x != x || y != y ? (float)(x + y) : nextafterf(x, y > x ? 1.0f / 0.0f : -1.0f / 0.0f);
}
OWN(long long, llrintf)(float x) { return (long long)rint(x); }
OWN(double, _chgsign)(double x) { return -x; }
OWN(float, _chgsignf)(float x) { return -x; }
OWN(double, fdim)(double x, double y) { return x != x || y != y ? x + y : x > y ? x - y : 0; }
OWN(float, fdimf)(float x, float y) { return x != x || y != y ? x + y : x > y ? x - y : 0; }

OWN(int, _fpclassf)(float x)
{
	/* A value too small for a normal single one is denormal, though a double holds it as a normal one. */
	const float size = x < 0 ? -x : x;
	return size > 0 && size < 1.17549435e-38f ? (x < 0 ? 0x10 : 0x80) : _fpclass(x);
}

/* The remainder, with the sign and the low bits of the quotient that was rounded to the nearest whole number. */
OWN(double, remquo)(double x, double y, int *quotient)
{
	const double rest = remainder(x, y);
	*quotient = 0;
	if (rest == rest && y - y == 0) {
		const double part = fmod(fabs(x), fabs(y) * 8);
		const int whole = (int)rint(part / fabs(y)) & 7;
		*quotient = (x < 0) != (y < 0) ? -whole : whole;
	}
	return rest;
}
OWN(float, remquof)(float x, float y, int *quotient) { return (float)raven_crt_remquo(x, y, quotient); }

/* Text as a number of the given size: 3 when it is too large, 4 when it is too small. */
OWN(int, _atodbl)(double *out, char *text)
{
	*out = raven_strtod(text, NULL);
	return *out - *out != 0 ? 3 : 0;
}
OWN(int, _atoflt)(float *out, char *text)
{
	const double value = raven_strtod(text, NULL);
	*out = (float)value;
	return *out - *out != 0 ? 3 : value != 0 && *out == 0 ? 4 : 0;
}

OWN(char *, _gcvt)(double value, int digits, char *buffer) { return _gcvt_s(buffer, digits > 0 ? (size_t)digits + 9 : 10, value, digits) ? NULL : buffer; }

/* ---- complex numbers ---- */

typedef struct { double value[2]; } DoubleComplex;
typedef struct { float value[2]; } FloatComplex;

OWN(DoubleComplex, _Cbuild)(double real, double imaginary) { return (DoubleComplex){{real, imaginary}}; }
OWN(FloatComplex, _FCbuild)(float real, float imaginary) { return (FloatComplex){{real, imaginary}}; }
OWN(double, creal)(DoubleComplex z) { return z.value[0]; }
OWN(double, cimag)(DoubleComplex z) { return z.value[1]; }
OWN(float, crealf)(FloatComplex z) { return z.value[0]; }
OWN(float, cimagf)(FloatComplex z) { return z.value[1]; }
OWN(double, _cabs)(DoubleComplex z) { return _hypot(z.value[0], z.value[1]); }
OWN(double, carg)(DoubleComplex z) { return atan2(z.value[1], z.value[0]); }
OWN(float, cargf)(FloatComplex z) { return (float)atan2(z.value[1], z.value[0]); }
OWN(DoubleComplex, cexp)(DoubleComplex z)
{
	const double size = exp(z.value[0]);
	return z.value[1] == 0 ? (DoubleComplex){{size, z.value[1]}} : (DoubleComplex){{size * cos(z.value[1]), size * sin(z.value[1])}};
}

/* ---- Bessel functions ---- */

#define EULER_GAMMA 0.57721566490153286061
#define PI 3.14159265358979323846

/* Those of the first kind and orders 0 to `top` at x > 0, by the recurrence run downwards from an order where they vanish: the sum
 * J0 + 2 (J2 + J4 + ...) = 1 gives their scale. */
static void bessel_down(double x, double *values, int top)
{
	int order = (int)x + 40 + (top > (int)x ? top - (int)x : 0);
	double above = 0, here = 1e-300, sum = 0;
	if (x < 1e-8) {
		values[0] = 1;
		for (int at = 1; at <= top; ++at)
			values[at] = values[at - 1] * x / (2 * at);
		return;
	}
	order += order & 1;
	for (int at = order; at >= 0; --at) {
		if (at <= top)
			values[at] = here;
		if (!(at & 1))
			sum += at ? 2 * here : here;
		if (at) {
			const double below = 2 * at / x * here - above;
			above = here;
			here = below;
		}
		if (fabs(here) > 1e250) {
			here *= 1e-250;
			above *= 1e-250;
			sum *= 1e-250;
			for (int kept = at; kept <= top; ++kept)
				values[kept] *= 1e-250;
		}
	}
	for (int at = 0; at <= top; ++at)
		values[at] /= sum;
}

/* Hankel's expansion for large x: the amplitude and phase of both kinds at order 0 or 1. */
static double bessel_far(int order, double x, int second)
{
	const double four = 4.0 * order * order, phase = x - (order * 0.5 + 0.25) * PI;
	double p = 1, q = 0, term = 1;
	for (int at = 1; at < 40; ++at) {
		const double odd = 2.0 * at - 1, next = term * (four - odd * odd) / (at * 8.0 * x);
		if (fabs(next) >= fabs(term) || fabs(next) < 1e-18)
			break;
		term = next;
		if (at & 1)
			q += (at & 2) ? -term : term;
		else
			p += (at & 2) ? -term : term;
	}
	return sqrt(2 / (PI * x)) * (second ? p * sin(phase) + q * cos(phase) : p * cos(phase) - q * sin(phase));
}

static double bessel_first(int order, double x)
{
	double values[2];
	if (x == 0)
		return order ? 0 : 1;
	if (x - x != 0)
		return x == x ? 0 : x;
	if (x > 25)
		return bessel_far(order, x, 0);
	bessel_down(x, values, 1);
	return values[order];
}

/* Neumann's series gives the second kind from the first. */
static double bessel_second(int order, double x)
{
	double values[82], sum = 0;
	if (x != x)
		return x;
	if (x <= 0) {
		set_errno(x == 0 ? 34 : 33);
		return x == 0 ? -1.0 / 0.0 : 0.0 / 0.0;
	}
	if (x - x != 0)
		return 0;
	if (x > 25)
		return bessel_far(order, x, 1);
	bessel_down(x, values, 81);
	for (int at = 1; at <= 40; ++at) {
		const double term = order ? values[2 * at + 1] * (2 * at + 1) / ((double)at * (at + 1)) : values[2 * at] * 2 / at;
		sum += at & 1 ? -term : term;
	}
	return order ? 2 / PI * ((log(x / 2) + EULER_GAMMA - 1) * values[1] - sum - values[0] / x) : 2 / PI * ((log(x / 2) + EULER_GAMMA) * values[0] - sum);
}

OWN(double, _j0)(double x) { return bessel_first(0, fabs(x)); }
OWN(double, _j1)(double x) { return x < 0 ? -bessel_first(1, -x) : bessel_first(1, x); }
OWN(double, _y0)(double x) { return bessel_second(0, x); }
OWN(double, _y1)(double x) { return bessel_second(1, x); }

/* Higher orders: upwards from the first two where that is stable, which is up to the argument for the first kind and always for the second. */
static double bessel_up(int order, double x, double before, double here)
{
	for (int at = 1; at < order && here - here == 0; ++at) {
		const double next = 2 * at / x * here - before;
		before = here;
		here = next;
	}
	return order ? here : before;
}

OWN(double, _jn)(int order, double x)
{
	const int odd = order & 1;
	double sign = 1;
	if (order < 0) {
		order = -order;
		sign = odd ? -1 : 1;
	}
	if (x < 0) {
		x = -x;
		sign = odd ? -sign : sign;
	}
	if (order < 2 || x == 0 || x - x != 0)
		return sign * (order > 1 && x == x ? 0 : bessel_first(order ? 1 : 0, x));
	if (order <= x)
		return sign * bessel_up(order, x, bessel_first(0, x), bessel_first(1, x));
	double *values = malloc(((size_t)order + 1) * sizeof *values);
	if (!values)
		return 0;
	bessel_down(x, values, order);
	const double result = values[order];
	free(values);
	return sign * result;
}

OWN(double, _yn)(int order, double x)
{
	const double sign = order < 0 && (order & 1) ? -1 : 1;
	if (order < 0)
		order = -order;
	return sign * (order < 2 || !(x > 0) ? bessel_second(order ? 1 : 0, x) : bessel_up(order, x, bessel_second(0, x), bessel_second(1, x)));
}
#undef PI
#undef EULER_GAMMA

/* The names 32-bit compilers call with the argument in XMM0, and the second in XMM1, for a result in XMM0. */
#ifdef __i386__
#define REGISTER_CALL(name, size, move, store) \
	__asm__(".section .drectve\n\t.ascii \" -export:__libm_sse2_" #name " -export:_o___libm_sse2_" #name "=__libm_sse2_" #name "\"\n\t.text\n" \
		".globl ___libm_sse2_" #name "\n___libm_sse2_" #name ":\n\t" \
		"subl $" #size " * 2, %esp\n\t" move " %xmm0, (%esp)\n\t" move " %xmm1, " #size "(%esp)\n\t" \
		"call _" #name "\n\t" store " (%esp)\n\t" move " (%esp), %xmm0\n\taddl $" #size " * 2, %esp\n\tret");
#define REGISTER_DOUBLE(name) REGISTER_CALL(name, 8, "movsd", "fstpl")
#define REGISTER_FLOAT(name) REGISTER_CALL(name, 4, "movss", "fstps")
REGISTER_DOUBLE(acos) REGISTER_DOUBLE(asin) REGISTER_DOUBLE(atan) REGISTER_DOUBLE(atan2) REGISTER_DOUBLE(cos) REGISTER_DOUBLE(exp)
REGISTER_DOUBLE(log) REGISTER_DOUBLE(log10) REGISTER_DOUBLE(pow) REGISTER_DOUBLE(sin) REGISTER_DOUBLE(tan)
REGISTER_FLOAT(acosf) REGISTER_FLOAT(asinf) REGISTER_FLOAT(atanf) REGISTER_FLOAT(cosf) REGISTER_FLOAT(expf) REGISTER_FLOAT(logf)
REGISTER_FLOAT(log10f) REGISTER_FLOAT(powf) REGISTER_FLOAT(sinf) REGISTER_FLOAT(tanf)
#endif
