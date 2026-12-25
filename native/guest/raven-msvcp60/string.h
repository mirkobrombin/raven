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

	own &append(const own &other) { return append(other, 0, npos); }
	own &append(const own &other, size_t at, size_t count)
	{
		if (other.length_ < at)
			_Xran();
		count = least(count, other.length_ - at);
		if (npos - length_ <= count)
			_Xlen();
		if (count && _Grow(length_ + count)) {
			T::copy(text_ + length_, other.text_ + at, count);
			_Eos(length_ + count);
		}
		return *this;
	}
	own &append(const E *text, size_t count)
	{
		if (within(text))
			return append(own(text, count));
		if (npos - length_ <= count)
			_Xlen();
		if (count && _Grow(length_ + count)) {
			T::copy(text_ + length_, text, count);
			_Eos(length_ + count);
		}
		return *this;
	}
	own &append(const E *text) { return append(text, T::length(text)); }
	own &append(size_t count, E letter)
	{
		if (npos - length_ <= count)
			_Xlen();
		if (count && _Grow(length_ + count)) {
			T::assign(text_ + length_, count, letter);
			_Eos(length_ + count);
		}
		return *this;
	}
	own &append(const E *first, const E *last) { return replace(end(), end(), first, last); }

	own &assign(const own &other) { return assign(other, 0, npos); }
	own &assign(const own &other, size_t at, size_t count)
	{
		if (other.length_ < at)
			_Xran();
		count = least(count, other.length_ - at);
		if (this == &other) {
			erase(at + count);
			erase(0, at);
		} else if (count && count == other.length_ && _Refcnt(other.text_) < FROZEN - 1) {
			_Tidy(true);
			text_ = other.text_;
			length_ = other.length_;
			room_ = other.room_;
			++_Refcnt(text_);
		} else if (_Grow(count, true)) {
			T::copy(text_, other.text_ + at, count);
			_Eos(count);
		}
		return *this;
	}
	own &assign(const E *text, size_t count)
	{
		if (within(text)) {
			const own copy(text, count);
			return assign(copy);
		}
		if (_Grow(count, true)) {
			T::copy(text_, text, count);
			_Eos(count);
		}
		return *this;
	}
	own &assign(const E *text) { return assign(text, T::length(text)); }
	own &assign(size_t count, E letter)
	{
		if (count == npos)
			_Xlen();
		if (_Grow(count, true)) {
			T::assign(text_, count, letter);
			_Eos(count);
		}
		return *this;
	}
	own &assign(const E *first, const E *last) { return replace(begin(), end(), first, last); }
