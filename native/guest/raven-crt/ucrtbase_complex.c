/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The functions of <complex.h>, in double precision: those for float and long double, which is double here, go through them. The
 * inverse functions take the square roots of 1 + z and 1 - z apart, which keeps the side of the branch cut the sign of zero names.
 * Included by ucrtbase.c after the types of ucrtbase_math.c. */

#define RE(z) ((z).value[0])
#define IM(z) ((z).value[1])

static DoubleComplex complex_of(double real, double imaginary) { return (DoubleComplex){{real, imaginary}}; }
static DoubleComplex times_i(DoubleComplex z) { return complex_of(-IM(z), RE(z)); }
static DoubleComplex times_minus_i(DoubleComplex z) { return complex_of(IM(z), -RE(z)); }

/* The inverse hyperbolic sine, exact near zero too. */
static double inverse_sinh(double x)
{
	const double size = fabs(x);
	if (size > 1e150)
		return copysign(log(size) + 0.69314718055994530942, x);
	return copysign(log1p(size + size * size / (1 + sqrt(size * size + 1))), x);
}

static DoubleComplex complex_product(DoubleComplex x, DoubleComplex y)
{
	return complex_of(RE(x) * RE(y) - IM(x) * IM(y), RE(x) * IM(y) + IM(x) * RE(y));
}

static DoubleComplex complex_sqrt(DoubleComplex z)
{
	const double real = RE(z), imaginary = IM(z), infinity = __builtin_inf();
	if (real == 0 && imaginary == 0)
		return complex_of(0, imaginary);
	if (fabs(imaginary) == infinity)
		return complex_of(infinity, imaginary);
	if (fabs(real) == infinity)
		return real > 0 ? complex_of(real, copysign(imaginary - imaginary, imaginary)) : complex_of(fabs(imaginary - imaginary), copysign(real, imaginary));
	/* Halves keep the sum of two large numbers in range. */
	const double root = sqrt(fabs(real) / 2 + _hypot(real / 2, imaginary / 2));
	return real >= 0 ? complex_of(root, imaginary / (2 * root)) : complex_of(fabs(imaginary) / (2 * root), copysign(root, imaginary));
}

static DoubleComplex complex_log(DoubleComplex z) { return complex_of(log(_hypot(RE(z), IM(z))), atan2(IM(z), RE(z))); }

static DoubleComplex complex_exp(DoubleComplex z)
{
	const double size = exp(RE(z));
	return IM(z) == 0 ? complex_of(size, IM(z)) : complex_of(size * cos(IM(z)), size * sin(IM(z)));
}

static DoubleComplex complex_sinh(DoubleComplex z)
{
	if (IM(z) == 0)
		return complex_of(sinh(RE(z)), IM(z));
	return complex_of(sinh(RE(z)) * cos(IM(z)), cosh(RE(z)) * sin(IM(z)));
}

static DoubleComplex complex_cosh(DoubleComplex z)
{
	if (IM(z) == 0)
		return complex_of(cosh(RE(z)), RE(z) * IM(z));
	return complex_of(cosh(RE(z)) * cos(IM(z)), sinh(RE(z)) * sin(IM(z)));
}

static DoubleComplex to_double(FloatComplex z) { return complex_of(z.value[0], z.value[1]); }
static FloatComplex to_single(DoubleComplex z) { return (FloatComplex){{(float)RE(z), (float)IM(z)}}; }

#define COMPLEX_FUNCTION(name, work) \
	OWN(DoubleComplex, name)(DoubleComplex z) { return work(z); } \
	OWN(DoubleComplex, name##l)(DoubleComplex z) { return work(z); } \
	OWN(FloatComplex, name##f)(FloatComplex z) { return to_single(work(to_double(z))); }

COMPLEX_FUNCTION(csqrt, complex_sqrt)
COMPLEX_FUNCTION(clog, complex_log)
COMPLEX_FUNCTION(cexp, complex_exp)
COMPLEX_FUNCTION(csinh, complex_sinh)
COMPLEX_FUNCTION(ccosh, complex_cosh)

#undef COMPLEX_FUNCTION
#undef RE
#undef IM
