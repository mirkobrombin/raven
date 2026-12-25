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

	E *begin()
	{
		_Freeze();
		return text_;
	}
	const E *begin() const { return text_; }
	E *end()
	{
		_Freeze();
		return _Psum(text_, length_);
	}
	const E *end() const { return _Psum(static_cast<const E *>(text_), length_); }
	reverse rbegin() { return reverse(end()); }
	const_reverse rbegin() const { return const_reverse(end()); }
	reverse rend() { return reverse(begin()); }
	const_reverse rend() const { return const_reverse(begin()); }
	E &at(size_t place)
	{
		if (length_ <= place)
			_Xran();
		_Freeze();
		return text_[place];
	}
	const E &at(size_t place) const
	{
		if (length_ <= place)
			_Xran();
		return text_[place];
	}
	E &operator[](size_t place)
	{
		if (length_ < place || !text_)
			return const_cast<E &>(*_Nullstr());
		_Freeze();
		return text_[place];
	}
	const E &operator[](size_t place) const { return length_ < place || !text_ ? *_Nullstr() : text_[place]; }
	const E *c_str() const { return text_ ? text_ : _Nullstr(); }
	const E *data() const { return c_str(); }
	size_t length() const { return length_; }
	size_t size() const { return length_; }
	size_t max_size() const
	{
		const size_t most = allocator_.max_size();
		return most <= 2 ? 1 : most - 2;
	}
	void resize(size_t count, E letter) { count <= length_ ? erase(count) : append(count - length_, letter); }
	void resize(size_t count) { resize(count, E(0)); }
	size_t capacity() const { return room_; }
	void reserve(size_t count = 0)
	{
		if (room_ < count)
			_Grow(count);
	}
	bool empty() const { return !length_; }
	size_t copy(E *to, size_t count, size_t at = 0) const
	{
		if (length_ < at)
			_Xran();
		count = least(count, length_ - at);
		if (count)
			T::copy(to, text_ + at, count);
		return count;
	}
	void swap(own &other)
	{
		E *const text = text_;
		const size_t length = length_, room = room_;
		text_ = other.text_;
		length_ = other.length_;
		room_ = other.room_;
		other.text_ = text;
		other.length_ = length;
		other.room_ = room;
	}

	size_t find(const own &other, size_t at = 0) const { return find(other.c_str(), at, other.length_); }
	size_t find(const E *text, size_t at, size_t count) const
	{
		if (!count && at <= length_)
			return at;
		for (; at < length_ && count <= length_ - at; ++at)
			if (!T::compare(text_ + at, text, count))
				return at;
		return npos;
	}
	size_t find(const E *text, size_t at = 0) const { return find(text, at, T::length(text)); }
	size_t find(E letter, size_t at = 0) const { return find(&letter, at, 1); }
	size_t rfind(const own &other, size_t at = npos) const { return rfind(other.c_str(), at, other.length_); }
	size_t rfind(const E *text, size_t at, size_t count) const
	{
		if (!count)
			return least(at, length_);
		if (count <= length_)
			for (at = least(at, length_ - count) + 1; at--;)
				if (!T::compare(text_ + at, text, count))
					return at;
		return npos;
	}
	size_t rfind(const E *text, size_t at = npos) const { return rfind(text, at, T::length(text)); }
	size_t rfind(E letter, size_t at = npos) const { return rfind(&letter, at, 1); }
	size_t find_first_of(const own &other, size_t at = 0) const { return find_first_of(other.c_str(), at, other.length_); }
	size_t find_first_of(const E *set, size_t at, size_t count) const { return forward(set, at, count, true); }
	size_t find_first_of(const E *set, size_t at = 0) const { return find_first_of(set, at, T::length(set)); }
	size_t find_first_of(E letter, size_t at = 0) const { return find(&letter, at, 1); }
	size_t find_last_of(const own &other, size_t at = npos) const { return find_last_of(other.c_str(), at, other.length_); }
	size_t find_last_of(const E *set, size_t at, size_t count) const { return backward(set, at, count, true); }
	size_t find_last_of(const E *set, size_t at = npos) const { return find_last_of(set, at, T::length(set)); }
	size_t find_last_of(E letter, size_t at = npos) const { return rfind(&letter, at, 1); }
	size_t find_first_not_of(const own &other, size_t at = 0) const { return find_first_not_of(other.c_str(), at, other.length_); }
	size_t find_first_not_of(const E *set, size_t at, size_t count) const { return forward(set, at, count, false); }
	size_t find_first_not_of(const E *set, size_t at = 0) const { return find_first_not_of(set, at, T::length(set)); }
	size_t find_first_not_of(E letter, size_t at = 0) const { return find_first_not_of(&letter, at, 1); }
	size_t find_last_not_of(const own &other, size_t at = npos) const { return find_last_not_of(other.c_str(), at, other.length_); }
	size_t find_last_not_of(const E *set, size_t at, size_t count) const { return backward(set, at, count, false); }
	size_t find_last_not_of(const E *set, size_t at = npos) const { return find_last_not_of(set, at, T::length(set)); }
	size_t find_last_not_of(E letter, size_t at = npos) const { return find_last_not_of(&letter, at, 1); }

	own substr(size_t at = 0, size_t count = npos) const { return own(*this, at, count); }
	int compare(const own &other) const { return compare(0, length_, other.c_str(), other.length_); }
	int compare(size_t at, size_t count, const own &other) const { return compare(at, count, other, 0, npos); }
	int compare(size_t at, size_t count, const own &other, size_t from, size_t with) const
	{
		if (other.length_ < from)
			_Xran();
		return compare(at, count, other.c_str() + from, least(with, other.length_ - from));
	}
	int compare(const E *text) const { return compare(0, length_, text, T::length(text)); }
	int compare(size_t at, size_t count, const E *text) const { return compare(at, count, text, T::length(text)); }
	int compare(size_t at, size_t count, const E *text, size_t with) const
	{
		if (length_ < at)
			_Xran();
		count = least(count, length_ - at);
		const int order = T::compare(_Psum(static_cast<const E *>(text_), at), text, least(count, with));
		return order ? order : count < with ? -1 : count != with;
	}
	A get_allocator() const { return allocator_; }

private:
	enum : unsigned { FROZEN = 255, LEAST_ROOM = 31 };

	static size_t least(size_t one, size_t two) { return one < two ? one : two; }
	bool within(const E *text) const { return text_ && text >= text_ && text <= text_ + length_; }
	/* Makes a gap of a new size in place of some of the characters, which the caller fills. */
	bool open(size_t at, size_t count, size_t added)
	{
		_Split();
		const size_t rest = length_ - at - count, total = length_ - count + added;
		if (added < count)
			T::move(text_ + at + added, text_ + at + count, rest);
		if (!_Grow(total))
			return false;
		if (added > count)
			T::move(text_ + at + added, text_ + at + count, rest);
		_Eos(total);
		return added != 0;
	}
	size_t forward(const E *set, size_t at, size_t count, bool wanted) const
	{
		if (count || !wanted)
			for (; at < length_; ++at)
				if ((T::find(set, count, text_[at]) != nullptr) == wanted)
					return at;
		return npos;
	}
	size_t backward(const E *set, size_t at, size_t count, bool wanted) const
	{
		if (length_ && (count || !wanted))
			for (at = least(at, length_ - 1) + 1; at--;)
				if ((T::find(set, count, text_[at]) != nullptr) == wanted)
					return at;
		return npos;
	}

	void _Copy(size_t count)
	{
		size_t room = count | LEAST_ROOM;
		if (max_size() < room)
			room = count;
		E *const made = allocator_.allocate(room + 2);
		const size_t length = length_;
		if (length)
			T::copy(made + 1, text_, least(length, room));
		_Tidy(true);
		text_ = made + 1;
		_Refcnt(text_) = 0;
		room_ = room;
		_Eos(least(length, room));
	}
	void _Eos(size_t count) { T::assign(text_[length_ = count], E(0)); }
	void _Freeze()
	{
		if (shared())
			_Grow(length_);
		if (text_)
			_Refcnt(text_) = FROZEN;
	}
	/* Makes room for that many characters in a text of its own; FALSE when nothing is to be put there. */
	bool _Grow(size_t count, bool trim = false)
	{
		if (max_size() < count)
			_Xlen();
		if (shared()) {
			if (!count) {
				_Tidy(true);
				return false;
			}
			_Copy(count);
			return true;
		}
		if (!count) {
			if (trim)
				_Tidy(true);
			else if (text_)
				_Eos(0);
			return false;
		}
		if (trim && (room_ > LEAST_ROOM || room_ < count)) {
			_Tidy(true);
			_Copy(count);
		} else if (!trim && room_ < count)
			_Copy(count);
		return true;
	}
	bool shared() const { return text_ && counter(text_) && counter(text_) != FROZEN; }
	static const E *__cdecl _Nullstr()
	{
		static const E _C = E(0);
		return &_C;
	}
	static size_t __cdecl _Pdif(const E *one, const E *two) { return one ? one - two : 0; }
	static const E *__cdecl _Psum(const E *text, size_t count) { return text ? text + count : text; }
	static E *__cdecl _Psum(E *text, size_t count) { return text ? text + count : text; }
	static unsigned char counter(const E *text) { return reinterpret_cast<const unsigned char *>(text)[-1]; }
	unsigned char &_Refcnt(const E *text) { return reinterpret_cast<unsigned char *>(const_cast<E *>(text))[-1]; }
	void _Split()
	{
		if (!shared())
			return;
		const own copy(text_, length_);
		E *const text = copy.text_;
		const size_t length = copy.length_;
		_Tidy(true);
		if (length && _Grow(length, true)) {
			T::copy(text_, text, length);
			_Eos(length);
		}
	}
	void _Tidy(bool built = false)
	{
		if (built && text_) {
			if (shared())
				--_Refcnt(text_);
			else
				allocator_.deallocate(text_ - 1, room_ + 2);
		}
		text_ = nullptr;
		length_ = room_ = 0;
	}

	A allocator_;
	E *text_;
	size_t length_, room_;
};

template <class E, class T, class A>
const size_t basic_string<E, T, A>::npos = size_t(-1);

typedef basic_string<char> string;
typedef basic_string<wchar_t> wstring;

}

namespace std {

/* The operators on texts, which programs import both as functions and as templates. */
#define COMPARES(sign) \
	template <class E, class T, class A> \
	EXPORT_BODY bool __cdecl operator sign(const basic_string<E, T, A> &one, const basic_string<E, T, A> &two) \
	{ \
		return one.compare(two) sign 0; \
	} \
	template <class E, class T, class A> \
	EXPORT_BODY bool __cdecl operator sign(const E *one, const basic_string<E, T, A> &two) \
	{ \
		return 0 sign two.compare(one); \
	} \
	template <class E, class T, class A> \
	EXPORT_BODY bool __cdecl operator sign(const basic_string<E, T, A> &one, const E *two) \
	{ \
		return one.compare(two) sign 0; \
	}
COMPARES(==)
COMPARES(!=)
COMPARES(<)
COMPARES(>)
COMPARES(<=)
COMPARES(>=)
#undef COMPARES

template <class E, class T, class A>
EXPORT_BODY basic_string<E, T, A> __cdecl operator+(const basic_string<E, T, A> &one, const basic_string<E, T, A> &two)
{
	return basic_string<E, T, A>(one) += two;
}
template <class E, class T, class A>
EXPORT_BODY basic_string<E, T, A> __cdecl operator+(const E *one, const basic_string<E, T, A> &two)
{
	return basic_string<E, T, A>(one) += two;
}
template <class E, class T, class A>
EXPORT_BODY basic_string<E, T, A> __cdecl operator+(E one, const basic_string<E, T, A> &two)
{
	return basic_string<E, T, A>(1, one) += two;
}
template <class E, class T, class A>
EXPORT_BODY basic_string<E, T, A> __cdecl operator+(const basic_string<E, T, A> &one, const E *two)
{
	return basic_string<E, T, A>(one) += two;
}
template <class E, class T, class A>
EXPORT_BODY basic_string<E, T, A> __cdecl operator+(const basic_string<E, T, A> &one, E two)
{
	return basic_string<E, T, A>(one) += two;
}

}
