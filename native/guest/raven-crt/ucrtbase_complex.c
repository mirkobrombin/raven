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

static DoubleComplex complex_tanh(DoubleComplex z)
{
	const double sine = sin(IM(z)), cosine = cos(IM(z));
	/* Beyond this the hyperbolic tangent is 1 to the last bit. */
	if (fabs(RE(z)) > 22)
		return complex_of(copysign(1, RE(z)), 4 * sine * cosine * exp(-2 * fabs(RE(z))));
	const double part = sinh(RE(z)), below = cosine * cosine + part * part;
	return complex_of(part * cosh(RE(z)) / below, sine * cosine / below);
}

static DoubleComplex complex_asin(DoubleComplex z)
{
	const DoubleComplex less = complex_sqrt(complex_of(1 - RE(z), -IM(z))), more = complex_sqrt(complex_of(1 + RE(z), IM(z)));
	return complex_of(atan2(RE(z), RE(less) * RE(more) - IM(less) * IM(more)), inverse_sinh(RE(less) * IM(more) - IM(less) * RE(more)));
}

static DoubleComplex complex_acos(DoubleComplex z)
{
	const DoubleComplex less = complex_sqrt(complex_of(1 - RE(z), -IM(z))), more = complex_sqrt(complex_of(1 + RE(z), IM(z)));
	return complex_of(2 * atan2(RE(less), RE(more)), inverse_sinh(RE(more) * IM(less) - IM(more) * RE(less)));
}

static DoubleComplex complex_acosh(DoubleComplex z)
{
	const DoubleComplex less = complex_sqrt(complex_of(RE(z) - 1, IM(z))), more = complex_sqrt(complex_of(RE(z) + 1, IM(z)));
	return complex_of(inverse_sinh(RE(less) * RE(more) + IM(less) * IM(more)), 2 * atan2(IM(less), RE(more)));
}

static DoubleComplex complex_atanh(DoubleComplex z)
{
	const double real = RE(z), imaginary = IM(z), away = (1 - real) * (1 - real) + imaginary * imaginary;
	return complex_of(log1p(4 * real / away) / 4, atan2(2 * imaginary, (1 - real) * (1 + real) - imaginary * imaginary) / 2);
}

static DoubleComplex complex_sin(DoubleComplex z) { return times_minus_i(complex_sinh(times_i(z))); }
static DoubleComplex complex_cos(DoubleComplex z) { return complex_cosh(times_i(z)); }
static DoubleComplex complex_tan(DoubleComplex z) { return times_minus_i(complex_tanh(times_i(z))); }
static DoubleComplex complex_asinh(DoubleComplex z) { return times_minus_i(complex_asin(times_i(z))); }
static DoubleComplex complex_atan(DoubleComplex z) { return times_minus_i(complex_atanh(times_i(z))); }
static DoubleComplex complex_conjugate(DoubleComplex z) { return complex_of(RE(z), -IM(z)); }

static DoubleComplex complex_log10(DoubleComplex z)
{
	const DoubleComplex natural = complex_log(z);
	return complex_of(RE(natural) / 2.30258509299404568402, IM(natural) / 2.30258509299404568402);
}

static DoubleComplex complex_pow(DoubleComplex base, DoubleComplex power)
{
	if (RE(base) == 0 && IM(base) == 0)
		return complex_of(RE(power) == 0 && IM(power) == 0, 0);
	return complex_exp(complex_product(power, complex_log(base)));
}

/* Every infinity is one point of the sphere. */
static DoubleComplex complex_projection(DoubleComplex z)
{
	const double infinity = __builtin_inf();
	return fabs(RE(z)) == infinity || fabs(IM(z)) == infinity ? complex_of(infinity, copysign(0, IM(z))) : z;
}

static DoubleComplex to_double(FloatComplex z) { return complex_of(z.value[0], z.value[1]); }
static FloatComplex to_single(DoubleComplex z) { return (FloatComplex){{(float)RE(z), (float)IM(z)}}; }

#define COMPLEX_FUNCTION(name, work) \
	OWN(DoubleComplex, name)(DoubleComplex z) { return work(z); } \
	OWN(DoubleComplex, name##l)(DoubleComplex z) { return work(z); } \
	OWN(FloatComplex, name##f)(FloatComplex z) { return to_single(work(to_double(z))); }

COMPLEX_FUNCTION(csqrt, complex_sqrt)
COMPLEX_FUNCTION(clog, complex_log)
COMPLEX_FUNCTION(clog10, complex_log10)
COMPLEX_FUNCTION(cexp, complex_exp)
COMPLEX_FUNCTION(csin, complex_sin)
COMPLEX_FUNCTION(ccos, complex_cos)
COMPLEX_FUNCTION(ctan, complex_tan)
COMPLEX_FUNCTION(casin, complex_asin)
COMPLEX_FUNCTION(cacos, complex_acos)
COMPLEX_FUNCTION(catan, complex_atan)
COMPLEX_FUNCTION(csinh, complex_sinh)
COMPLEX_FUNCTION(ccosh, complex_cosh)
COMPLEX_FUNCTION(ctanh, complex_tanh)
COMPLEX_FUNCTION(casinh, complex_asinh)
COMPLEX_FUNCTION(cacosh, complex_acosh)
COMPLEX_FUNCTION(catanh, complex_atanh)
COMPLEX_FUNCTION(conj, complex_conjugate)
COMPLEX_FUNCTION(cproj, complex_projection)

OWN(DoubleComplex, cpow)(DoubleComplex base, DoubleComplex power) { return complex_pow(base, power); }
OWN(DoubleComplex, cpowl)(DoubleComplex base, DoubleComplex power) { return complex_pow(base, power); }
OWN(FloatComplex, cpowf)(FloatComplex base, FloatComplex power) { return to_single(complex_pow(to_double(base), to_double(power))); }

OWN(double, cabs)(DoubleComplex z) { return _hypot(RE(z), IM(z)); }
OWN(double, cabsl)(DoubleComplex z) { return _hypot(RE(z), IM(z)); }
OWN(float, cabsf)(FloatComplex z) { return (float)_hypot(z.value[0], z.value[1]); }
OWN(double, cargl)(DoubleComplex z) { return atan2(IM(z), RE(z)); }
OWN(double, creall)(DoubleComplex z) { return RE(z); }
OWN(double, cimagl)(DoubleComplex z) { return IM(z); }
OWN(double, norm)(DoubleComplex z) { return RE(z) * RE(z) + IM(z) * IM(z); }
OWN(double, norml)(DoubleComplex z) { return RE(z) * RE(z) + IM(z) * IM(z); }
OWN(float, normf)(FloatComplex z) { return z.value[0] * z.value[0] + z.value[1] * z.value[1]; }

/* The products the compiler has no operator for: of two complex numbers, and of one with a real number. */
OWN(DoubleComplex, _LCbuild)(double real, double imaginary) { return complex_of(real, imaginary); }
OWN(DoubleComplex, _Cmulcc)(DoubleComplex x, DoubleComplex y) { return complex_product(x, y); }
OWN(DoubleComplex, _LCmulcc)(DoubleComplex x, DoubleComplex y) { return complex_product(x, y); }
OWN(FloatComplex, _FCmulcc)(FloatComplex x, FloatComplex y) { return to_single(complex_product(to_double(x), to_double(y))); }
OWN(DoubleComplex, _Cmulcr)(DoubleComplex x, double y) { return complex_of(RE(x) * y, IM(x) * y); }
OWN(DoubleComplex, _LCmulcr)(DoubleComplex x, double y) { return complex_of(RE(x) * y, IM(x) * y); }
OWN(FloatComplex, _FCmulcr)(FloatComplex x, float y) { return (FloatComplex){{x.value[0] * y, x.value[1] * y}}; }

#undef COMPLEX_FUNCTION
#undef RE
#undef IM
