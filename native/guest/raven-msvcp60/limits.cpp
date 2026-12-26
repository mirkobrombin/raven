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

EXPORT double __cdecl _Poly(double at, const double *factors, int power)
{
	double sum = *factors;
	while (--power >= 0)
		sum = sum * at + *++factors;
	return sum;
}
EXPORT long double __cdecl _LPoly(long double at, const long double *factors, int power)
{
	return _Poly(at, reinterpret_cast<const double *>(factors), power);
}

/* A number out of its text, times a power of ten. */
EXPORT double __cdecl _Stod(const char *text, char **end, long power)
{
	const double value = strtod(text, end);
	return power ? value * pow(10, power) : value;
}
EXPORT float __cdecl _Stof(const char *text, char **end, long power) { return float(_Stod(text, end, power)); }
EXPORT long double __cdecl _Stold(const char *text, char **end, long power) { return _Stod(text, end, power); }

}

namespace std {

struct EXPORT _Num_base {
	_Num_base &operator=(const _Num_base &) = default;
	_Num_base &operator=(_Num_base &&) = default;
};
struct EXPORT _Num_int_base : public _Num_base {
	_Num_int_base &operator=(const _Num_int_base &) = default;
	_Num_int_base &operator=(_Num_int_base &&) = default;
};
struct EXPORT _Num_float_base : public _Num_base {
	_Num_float_base &operator=(const _Num_float_base &) = default;
	_Num_float_base &operator=(_Num_float_base &&) = default;
};

template <class N>
class numeric_limits {};

#define LIMITS(N, base, least, most, step, rounding, huge, none, signals, tiny) \
	template <> \
	class EXPORT numeric_limits<N> : public base { \
	public: \
		numeric_limits &operator=(const numeric_limits &) = default; \
		numeric_limits &operator=(numeric_limits &&) = default; \
		static N __cdecl min() { return least; } \
		static N __cdecl max() { return most; } \
		static N __cdecl epsilon() { return step; } \
		static N __cdecl round_error() { return rounding; } \
		static N __cdecl denorm_min() { return tiny; } \
		static N __cdecl infinity() { return huge; } \
		static N __cdecl quiet_NaN() { return none; } \
		static N __cdecl signaling_NaN() { return signals; } \
	};
#define WHOLE(N, least, most) LIMITS(N, _Num_int_base, static_cast<N>(least), static_cast<N>(most), 0, 0, 0, 0, 0, static_cast<N>(least))
WHOLE(char, -128, 127)
WHOLE(wchar_t, 0, 0xffff)
WHOLE(bool, false, true)
WHOLE(signed char, -128, 127)
WHOLE(unsigned char, 0, 255)
WHOLE(short, -32768, 32767)
WHOLE(int, -0x7fffffff - 1, 0x7fffffff)
WHOLE(unsigned int, 0, 0xffffffff)
WHOLE(long, -0x7fffffffL - 1, 0x7fffffffL)
WHOLE(unsigned long, 0, 0xffffffffUL)
LIMITS(float, _Num_float_base, 1.175494351e-38F, 3.402823466e+38F, 1.192092896e-07F, 0.5F, _FInf.value, _FNan.value, _FSnan.value, _FDenorm.value)
LIMITS(double, _Num_float_base, 2.2250738585072014e-308, 1.7976931348623158e+308, 2.2204460492503131e-16, 0.5, _Inf.value, _Nan.value, _Snan.value,
	_Denorm.value)
LIMITS(long double, _Num_float_base, 2.2250738585072014e-308, 1.7976931348623158e+308, 2.2204460492503131e-16, 0.5, _LInf.value, _LNan.value,
	_LSnan.value, _LDenorm.value)

}
