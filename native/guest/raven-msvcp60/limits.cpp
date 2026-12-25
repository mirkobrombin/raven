/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The limits of the kinds of numbers, and the few functions of C the complex numbers stand on. */
#include "base.h"

/* A number under its bits. */
union raven_double {
	unsigned __int64 bits;
	double value;
};
union raven_float {
	unsigned int bits;
	float value;
};

enum { TOO_LARGE = 1, NOT_A_NUMBER = 2, FINITE = -1 };

extern "C" {

#define CONSTANTS(name, double_bits, float_bits) \
	extern EXPORT const raven_double _##name = { double_bits }; \
	extern EXPORT const raven_double _L##name = { double_bits }; \
	extern EXPORT const raven_float _F##name = { float_bits };
CONSTANTS(Denorm, 1, 1)
CONSTANTS(Eps, 0x3cb0000000000000, 0x34000000)
CONSTANTS(Inf, 0x7ff0000000000000, 0x7f800000)
CONSTANTS(Nan, 0x7ff8000000000000, 0x7fc00000)
CONSTANTS(Snan, 0x7ff0000000000001, 0x7f800001)
CONSTANTS(Rteps, 0x3e40000000000000, 0x39800000)
CONSTANTS(Xbig, 0x4033000000000000, 0x41100000)
#undef CONSTANTS
extern EXPORT const raven_double _Hugeval = { 0x7ff0000000000000 };

/* What kind of number it is: none at all, infinite, finite, or zero. */
EXPORT short __cdecl _Dtest(double *value)
{
	const raven_double number = { .value = *value };
	const unsigned __int64 size = number.bits & 0x7fffffffffffffff;
	return size > 0x7ff0000000000000 ? NOT_A_NUMBER : size == 0x7ff0000000000000 ? TOO_LARGE : size ? FINITE : 0;
}
EXPORT short __cdecl _LDtest(long double *value) { return _Dtest(reinterpret_cast<double *>(value)); }
EXPORT short __cdecl _FDtest(float *value)
{
	const raven_float number = { .value = *value };
	const unsigned int size = number.bits & 0x7fffffff;
	return size > 0x7f800000 ? NOT_A_NUMBER : size == 0x7f800000 ? TOO_LARGE : size ? FINITE : 0;
}

EXPORT short __cdecl _Dscale(double *value, long power)
{
	const short kind = _Dtest(value);
	if (kind != FINITE)
		return kind;
	*value = ldexp(*value, power > 5000 ? 5000 : power < -5000 ? -5000 : int(power));
	return _Dtest(value);
}
EXPORT short __cdecl _LDscale(long double *value, long power) { return _Dscale(reinterpret_cast<double *>(value), power); }
EXPORT short __cdecl _FDscale(float *value, long power)
{
	const short kind = _FDtest(value);
	if (kind != FINITE)
		return kind;
	*value = float(ldexp(*value, power > 5000 ? 5000 : power < -5000 ? -5000 : int(power)));
	return _FDtest(value);
}

/* Moves the fraction of a number below the normal ones up to its place, and returns the power that belongs to it. */
EXPORT short __cdecl _Dnorm(unsigned short *words)
{
	unsigned __int64 bits;
	memcpy(&bits, words, sizeof bits);
	const unsigned __int64 sign = bits & 0x8000000000000000;
	unsigned __int64 fraction = bits & 0x000fffffffffffff;
	short power = 0;
	if (fraction) {
		for (power = 1; !(fraction & 0x0010000000000000); --power)
			fraction <<= 1;
		fraction &= 0x000fffffffffffff;
	}
	bits = sign | fraction;
	memcpy(words, &bits, sizeof bits);
	return power;
}
EXPORT short __cdecl _FDnorm(unsigned short *words)
{
	unsigned int bits;
	memcpy(&bits, words, sizeof bits);
	const unsigned int sign = bits & 0x80000000;
	unsigned int fraction = bits & 0x007fffff;
	short power = 0;
	if (fraction) {
		for (power = 1; !(fraction & 0x00800000); --power)
			fraction <<= 1;
		fraction &= 0x007fffff;
	}
	bits = sign | fraction;
	memcpy(words, &bits, sizeof bits);
	return power;
}

/* The exponential times another number, which may bring a result too large by itself back into range. */
EXPORT short __cdecl _Exp(double *value, double factor, short power)
{
	const short kind = _Dtest(value);
	if (kind == NOT_A_NUMBER || !factor) {
		if (kind != NOT_A_NUMBER)
			*value = factor;
		return _Dtest(value);
	}
	if (kind == TOO_LARGE)
		*value = *value < 0 ? 0 : *value * factor;
	else {
		const double halves = *value / 0.69314718055994530942;
		const long whole = halves > 10000 ? 10000 : halves < -10000 ? -10000 : long(halves);
		*value = exp(*value - whole * 0.69314718036912381649 - whole * 1.90821492927058770002e-10) * factor;
		return _Dscale(value, whole + power);
	}
	return _Dtest(value);
}
EXPORT short __cdecl _LExp(long double *value, long double factor, short power) { return _Exp(reinterpret_cast<double *>(value), factor, power); }
EXPORT short __cdecl _FExp(float *value, float factor, short power)
{
	double wide = *value;
	_Exp(&wide, factor, power);
	*value = float(wide);
	return _FDtest(value);
}

static double half_exponential(double value, double factor, double sign)
{
	const short kind = _Dtest(&value);
	if (kind == NOT_A_NUMBER)
		return value;
	const double size = value < 0 ? -value : value;
	double large = size, small = -size;
	if (kind == TOO_LARGE)
		large = factor ? size * factor : factor;
	else {
		_Exp(&large, factor, -1);
		_Exp(&small, factor, -1);
		large += sign * small;
	}
	return sign < 0 && value < 0 ? -large : large;
}
EXPORT double __cdecl _Cosh(double value, double factor) { return half_exponential(value, factor, 1); }
EXPORT double __cdecl _Sinh(double value, double factor)
{
	const double size = value < 0 ? -value : value;
	return size < 0.25 ? sinh(value) * factor : half_exponential(value, factor, -1);
}
EXPORT long double __cdecl _LCosh(long double value, long double factor) { return _Cosh(value, factor); }
EXPORT long double __cdecl _LSinh(long double value, long double factor) { return _Sinh(value, factor); }
EXPORT float __cdecl _FCosh(float value, float factor) { return float(_Cosh(value, factor)); }
EXPORT float __cdecl _FSinh(float value, float factor) { return float(_Sinh(value, factor)); }
