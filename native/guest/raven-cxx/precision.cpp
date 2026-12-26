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
