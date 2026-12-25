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

	own &insert(size_t at, const own &other) { return insert(at, other, 0, npos); }
	own &insert(size_t at, const own &other, size_t from, size_t count)
	{
		if (length_ < at || other.length_ < from)
			_Xran();
		count = least(count, other.length_ - from);
		if (npos - length_ <= count)
			_Xlen();
		if (this == &other) {
			const own copy(other, from, count);
			return replace(at, 0, copy);
		}
		if (count && open(at, 0, count))
			T::copy(text_ + at, other.text_ + from, count);
		return *this;
	}
	own &insert(size_t at, const E *text, size_t count) { return replace(at, 0, text, count); }
	own &insert(size_t at, const E *text) { return insert(at, text, T::length(text)); }
	own &insert(size_t at, size_t count, E letter) { return replace(at, 0, count, letter); }
	E *insert(E *at, E letter)
	{
		const size_t place = _Pdif(at, begin());
		insert(place, 1, letter);
		return begin() + place;
	}
	void insert(E *at, size_t count, E letter) { insert(_Pdif(at, begin()), count, letter); }
	void insert(E *at, const E *first, const E *last) { replace(at, at, first, last); }

	own &erase(size_t at = 0, size_t count = npos)
	{
		if (length_ < at)
			_Xran();
		_Split();
		count = least(count, length_ - at);
		if (count) {
			T::move(text_ + at, text_ + at + count, length_ - at - count);
			const size_t left = length_ - count;
			if (_Grow(left))
				_Eos(left);
		}
		return *this;
	}
	E *erase(E *at)
	{
		const size_t place = _Pdif(at, begin());
		erase(place, 1);
		return _Psum(text_, place);
	}
	E *erase(E *first, E *last)
	{
		const size_t place = _Pdif(first, begin());
		erase(place, _Pdif(last, first));
		return _Psum(text_, place);
	}

	own &replace(size_t at, size_t count, const own &other) { return replace(at, count, other, 0, npos); }
	own &replace(size_t at, size_t count, const own &other, size_t from, size_t added)
	{
		if (other.length_ < from)
			_Xran();
		return replace(at, count, _Psum(other.text_, from), least(added, other.length_ - from));
	}
	own &replace(size_t at, size_t count, const E *text, size_t added)
	{
		if (length_ < at)
			_Xran();
		count = least(count, length_ - at);
		if (npos - added <= length_ - count)
			_Xlen();
		if (within(text)) {
			const own copy(text, added);
			if (open(at, count, added))
				T::copy(text_ + at, copy.text_, added);
		} else if (open(at, count, added))
			T::copy(text_ + at, text, added);
		return *this;
	}
	own &replace(size_t at, size_t count, const E *text) { return replace(at, count, text, T::length(text)); }
	own &replace(size_t at, size_t count, size_t added, E letter)
	{
		if (length_ < at)
			_Xran();
		count = least(count, length_ - at);
		if (npos - added <= length_ - count)
			_Xlen();
		if (open(at, count, added))
			T::assign(text_ + at, added, letter);
		return *this;
	}
	own &replace(E *first, E *last, const own &other) { return replace(_Pdif(first, begin()), _Pdif(last, first), other); }
	own &replace(E *first, E *last, const E *text, size_t added) { return replace(_Pdif(first, begin()), _Pdif(last, first), text, added); }
	own &replace(E *first, E *last, const E *text) { return replace(_Pdif(first, begin()), _Pdif(last, first), text); }
	own &replace(E *first, E *last, size_t added, E letter) { return replace(_Pdif(first, begin()), _Pdif(last, first), added, letter); }
	own &replace(E *first, E *last, const E *from, const E *to) { return replace(_Pdif(first, begin()), _Pdif(last, first), from, _Pdif(to, from)); }
