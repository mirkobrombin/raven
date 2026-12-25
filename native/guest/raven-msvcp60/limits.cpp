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
