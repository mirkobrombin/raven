/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Text of the C++ library of Visual C++ 6. Copies share their characters until one of them is changed: the byte before the text counts
 * the other owners, and holds FROZEN once the program was given a way to write into it. */
#pragma once
#include "base.h"

namespace std {

template <class E, class T = char_traits<E>, class A = allocator<E>>
class EXPORT basic_string {
public:
	typedef basic_string<E, T, A> own;
	typedef E *pointer;
	typedef const E *const_pointer;
	typedef reverse_iterator<const E *, E, const E &, const E *, ptrdiff_t> const_reverse;
	typedef reverse_iterator<E *, E, E &, E *, ptrdiff_t> reverse;
	static const size_t npos;

	explicit basic_string(const A &with = A()) : allocator_(with) { _Tidy(); }
	basic_string(const own &other) : allocator_(other.allocator_)
	{
		_Tidy();
		assign(other, 0, npos);
	}
	basic_string(const own &other, size_t at, size_t count, const A &with = A()) : allocator_(with)
	{
		_Tidy();
		assign(other, at, count);
	}
	basic_string(const E *text, size_t count, const A &with = A()) : allocator_(with)
	{
		_Tidy();
		assign(text, count);
	}
	basic_string(const E *text, const A &with = A()) : allocator_(with)
	{
		_Tidy();
		assign(text);
	}
	basic_string(size_t count, E letter, const A &with = A()) : allocator_(with)
	{
		_Tidy();
		assign(count, letter);
	}
	basic_string(const E *first, const E *last, const A &with = A()) : allocator_(with)
	{
		_Tidy();
		assign(first, last);
	}
	~basic_string() { _Tidy(true); }

	own &operator=(const own &other) { return assign(other); }
	own &operator=(const E *text) { return assign(text); }
	own &operator=(E letter) { return assign(1, letter); }
	own &operator+=(const own &other) { return append(other); }
	own &operator+=(const E *text) { return append(text); }
	own &operator+=(E letter) { return append(1, letter); }
