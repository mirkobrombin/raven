// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Functions on numbers that the C runtimes before 2013 have under older names or not at all.

#if RAVEN_CXX_VERSION < 120

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#undef copysign
#undef copysignf
// The compiler takes these for its own otherwise.
#pragma function(_dclass, _ldclass, copysign, copysignf)

extern "C" {

double __cdecl copysign(double value, double sign)
{
	return _copysign(value, sign);
}

float __cdecl copysignf(float value, float sign)
{
	return static_cast<float>(_copysign(value, sign));
}

short __cdecl _dclass(double value)
{
	const int kind = _fpclass(value);
	if (kind & (_FPCLASS_SNAN | _FPCLASS_QNAN))
		return FP_NAN;
	if (kind & (_FPCLASS_NINF | _FPCLASS_PINF))
		return FP_INFINITE;
	if (kind & (_FPCLASS_ND | _FPCLASS_PD))
		return FP_SUBNORMAL;
	return kind & (_FPCLASS_NZ | _FPCLASS_PZ) ? FP_ZERO : FP_NORMAL;
}

short __cdecl _ldclass(long double value)
{
	return _dclass(static_cast<double>(value));
}

float __cdecl strtof(const char *text, char **end)
{
	return static_cast<float>(strtod(text, end));
}

}

#if RAVEN_CXX_VERSION <= 90
#pragma function(cos, exp, pow, sin, tan, copysignl, scalbn, scalbnf, ilogb, ilogbf, hypot, _dsign, _ldsign, _fdsign)

extern "C" {

long double __cdecl copysignl(long double value, long double sign)
{
	return _copysign(static_cast<double>(value), static_cast<double>(sign));
}

double __cdecl scalbn(double value, int power)
{
	return ldexp(value, power);
}

float __cdecl scalbnf(float value, int power)
{
	return static_cast<float>(ldexp(value, power));
}

int __cdecl ilogb(double value)
{
	switch (_dclass(value)) {
	case FP_ZERO:
		return FP_ILOGB0;
	case FP_NAN:
		return FP_ILOGBNAN;
	case FP_INFINITE:
		return INT_MAX;
	}
	return static_cast<int>(_logb(value));
}

int __cdecl ilogbf(float value)
{
	return ilogb(value);
}

double __cdecl hypot(double first, double second)
{
	return _hypot(first, second);
}
