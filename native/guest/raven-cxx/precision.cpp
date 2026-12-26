// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The functions on numbers of several words that Visual C++ 2012 and 2013 exported and later libraries dropped: difference, reciprocal and
// square root, over the sums and products the library still has. A number is the sum of its `n` words, the largest first.

#include "xmath.hpp"

namespace {

template <class T>
struct Words {
	T *(*set)(T *, int, T) noexcept;
	T *(*add_word)(T *, int, T) noexcept;
	T *(*times_word)(T *, int, T) noexcept;
	T *(*add)(T *, int, const T *, int) noexcept;
	T *(*times)(T *, int, const T *, int, T *) noexcept;
	short (*test)(T *) noexcept;
	T infinite, no_number;
};

const Words<double> doubles = {_Xp_setw, _Xp_addh, _Xp_mulh, _Xp_addx, _Xp_mulx, _Dtest, _Inf._Double, _Nan._Double};
const Words<float> floats = {_FXp_setw, _FXp_addh, _FXp_mulh, _FXp_addx, _FXp_mulx, _FDtest, _FInf._Float, _FNan._Float};
const Words<long double> longs = {_LXp_setw, _LXp_addh, _LXp_mulh, _LXp_addx, _LXp_mulx, _LDtest, _LInf._Long_double, _LNan._Long_double};

template <class T>
void copy(T *to, const T *from, int n)
{
	for (int index = 0; index < n; ++index)
		to[index] = from[index];
}

template <class T>
T *subtract(const Words<T> &words, T *p, int n, const T *q, int m)
{
	for (int index = 0; index < m && q[index] != T(0); ++index)
		words.add_word(p, n, -q[index]);
	return p;
}

// Newton's steps for 1/x from the estimate in one word; each doubles the number of words that are right. `space` holds four numbers.
template <class T>
T *invert(const Words<T> &words, T *p, int n, T *space)
{
	if (n <= 0)
		return p;
	const short kind = words.test(p);
	if (kind >= 0) {
		if (kind != _NANCODE)
			words.set(p, n, kind == _INFCODE ? T(0) : words.infinite);
		return p;
	}
	T *const negative = space, *const step = space + n, *const products = space + 2 * n;
	copy(negative, p, n);
	words.times_word(negative, n, T(-1));
	words.set(p, n, T(1) / p[0]);
	for (int right = 1; right < 2 * n; right *= 2) {
		copy(step, p, n);
		words.times(step, n, negative, n, products);
		words.add_word(step, n, T(1));
		words.times(step, n, p, n, products);
		words.add(p, n, step, n);
	}
	return p;
}

// The same for 1/sqrt(x), which times x is the root.
template <class T>
T *take_root(const Words<T> &words, T *p, int n, T *space)
{
	if (n <= 0)
		return p;
	const short kind = words.test(p);
	if (kind == 0 || kind == _NANCODE || (kind == _INFCODE && p[0] > T(0)))
		return p;
	if (p[0] < T(0)) {
		_Feraise(_FE_INVALID);
		return words.set(p, n, words.no_number);
	}
	T *const value = space, *const step = space + n, *const products = space + 2 * n;
	copy(value, p, n);
	words.set(p, n, T(1) / sqrt(p[0]));
	for (int right = 1; right < 2 * n; right *= 2) {
		copy(step, p, n);
		words.times(step, n, p, n, products);
		words.times(step, n, value, n, products);
		words.times_word(step, n, T(-1));
		words.add_word(step, n, T(1));
		words.times(step, n, p, n, products);
		words.times_word(step, n, T(0.5));
		words.add(p, n, step, n);
	}
	return words.times(p, n, value, n, products);
}

}

extern "C" {

extern const _Dconst _Zero = {{0}};
extern const _Dconst _FZero = {{0}};
extern const _Dconst _LZero = {{0}};

double *__cdecl _Xp_subx(double *p, int n, const double *q, int m)
{
	return subtract(doubles, p, n, q, m);
}

float *__cdecl _FXp_subx(float *p, int n, const float *q, int m)
{
	return subtract(floats, p, n, q, m);
}

long double *__cdecl _LXp_subx(long double *p, int n, const long double *q, int m)
{
	return subtract(longs, p, n, q, m);
}

double *__cdecl _Xp_invx(double *p, int n, double *space)
{
	return invert(doubles, p, n, space);
}

float *__cdecl _FXp_invx(float *p, int n, float *space)
{
	return invert(floats, p, n, space);
}

long double *__cdecl _LXp_invx(long double *p, int n, long double *space)
{
	return invert(longs, p, n, space);
}

double *__cdecl _Xp_sqrtx(double *p, int n, double *space)
{
	return take_root(doubles, p, n, space);
}

float *__cdecl _FXp_sqrtx(float *p, int n, float *space)
{
	return take_root(floats, p, n, space);
}

long double *__cdecl _LXp_sqrtx(long double *p, int n, long double *space)
{
	return take_root(longs, p, n, space);
}

// The lowest sixteen bits of a number.
unsigned short *__cdecl _Plsw(double *value) noexcept
{
	return &reinterpret_cast<_Dval *>(value)->_Sh[_D3];
}

unsigned short *__cdecl _FPlsw(float *value) noexcept
{
	return &reinterpret_cast<_Fval *>(value)->_Sh[_F1];
}

unsigned short *__cdecl _LPlsw(long double *value) noexcept
{
	return &reinterpret_cast<_Lval *>(value)->_Sh[_L3];
}

}
