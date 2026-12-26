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

int __cdecl _dsign(double value)
{
	unsigned long long bits;
	memcpy(&bits, &value, sizeof(bits));
	return static_cast<int>(bits >> 48 & 0x8000);
}

int __cdecl _ldsign(long double value)
{
	return _dsign(static_cast<double>(value));
}

int __cdecl _fdsign(float value)
{
	return _dsign(value);
}

}
#endif

#if RAVEN_CXX_VERSION <= 100 && defined(_M_IX86)
// The compiler calls these with the number in xmm0 and wants the answer there.
extern "C" __declspec(naked) void _libm_sse2_sqrt_precise()
{
	__asm {
		sqrtsd xmm0, xmm0
		ret
	}
}

extern "C" __declspec(naked) void _libm_sse2_log_precise()
{
	__asm {
		sub esp, 8
		movsd qword ptr [esp], xmm0
		fldln2
		fld qword ptr [esp]
		fyl2x
		fstp qword ptr [esp]
		movsd xmm0, qword ptr [esp]
		add esp, 8
		ret
	}
}

#if RAVEN_CXX_VERSION <= 90
#define PASS_NUMBER(name) \
	extern "C" double __cdecl raven_##name(double value) { return name(value); } \
	extern "C" __declspec(naked) void _libm_sse2_##name##_precise() \
	{ \
		__asm { sub esp, 8 } \
		__asm { movsd qword ptr [esp], xmm0 } \
		__asm { call raven_##name } \
		__asm { fstp qword ptr [esp] } \
		__asm { movsd xmm0, qword ptr [esp] } \
		__asm { add esp, 8 } \
		__asm { ret } \
	}

PASS_NUMBER(cos)
PASS_NUMBER(exp)
PASS_NUMBER(sin)
PASS_NUMBER(tan)

extern "C" double __cdecl raven_pow(double value, double power)
{
	return pow(value, power);
}

extern "C" __declspec(naked) void _libm_sse2_pow_precise()
{
	__asm {
		sub esp, 16
		movsd qword ptr [esp], xmm0
		movsd qword ptr [esp + 8], xmm1
		call raven_pow
		fstp qword ptr [esp]
		movsd xmm0, qword ptr [esp]
		add esp, 16
		ret
	}
}
#endif
#endif

#endif
