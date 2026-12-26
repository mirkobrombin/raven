// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The strings, allocators and character traits of msvcp90.dll, whose functions programs of Visual C++ 2008 import one by one. Those of the
// newer library have the same shape in memory there, but other names, so this file includes none of its headers.

#if RAVEN_CXX_VERSION <= 90

#include <stddef.h>
#include <string.h>
#include <wchar.h>

extern "C" __declspec(noreturn) void __cdecl _invalid_parameter_noinfo_noreturn(void);
void *__cdecl operator new(size_t size);
void __cdecl operator delete(void *memory) noexcept;

// What throws the errors of strings, in vc2008.cpp.
__declspec(noreturn) void __cdecl raven_string_too_long();
__declspec(noreturn) void __cdecl raven_string_place();
__declspec(noreturn) void __cdecl raven_string_argument();

namespace std {

class __declspec(dllexport) _Container_base_secure {};

class __declspec(dllexport) _String_base : public _Container_base_secure {
public:
	__declspec(noreturn) static void __cdecl _Xlen() { raven_string_too_long(); }
	__declspec(noreturn) static void __cdecl _Xran() { raven_string_place(); }
	__declspec(noreturn) static void __cdecl _Xinvarg() { raven_string_argument(); }
};

template <class T>
struct _Allocator_base {
	typedef T value_type;
};

template <class T>
class allocator : public _Allocator_base<T> {
public:
	allocator() throw() {}
	allocator(const allocator &) throw() {}
	allocator &operator=(const allocator &) = default;
	T *address(T &value) const { return &value; }
	const T *address(const T &value) const { return &value; }
	T *allocate(size_t count) { return static_cast<T *>(::operator new(count <= size_t(-1) / sizeof(T) ? count * sizeof(T) : size_t(-1))); }
	T *allocate(size_t count, const void *) { return allocate(count); }
	void deallocate(T *memory, size_t) { ::operator delete(memory); }
	void construct(T *place, const T &value) { *place = value; }
	void destroy(T *) {}
	size_t max_size() const throw() { return size_t(-1) / sizeof(T); }
};

template <class E>
struct raven_letters;

template <>
struct raven_letters<char> {
	typedef int number;
	static const number end = -1;
	static number wide(char letter) { return static_cast<unsigned char>(letter); }
};

template <>
struct raven_letters<wchar_t> {
	typedef unsigned short number;
	static const number end = 0xffff;
	static number wide(wchar_t letter) { return letter; }
};

template <>
struct raven_letters<unsigned short> {
	typedef unsigned short number;
	static const number end = 0xffff;
	static number wide(unsigned short letter) { return letter; }
};

template <class E>
struct char_traits {
	typedef raven_letters<E> letters;
	typedef typename letters::number int_type;

	static void __cdecl assign(E &to, const E &from) { to = from; }
	static E *__cdecl assign(E *to, size_t count, E letter)
	{
		for (size_t at = 0; at < count; ++at)
			to[at] = letter;
		return to;
	}
	static bool __cdecl eq(const E &left, const E &right) { return left == right; }
	static bool __cdecl lt(const E &left, const E &right) { return letters::wide(left) < letters::wide(right); }
	static int __cdecl compare(const E *left, const E *right, size_t count)
	{
		for (size_t at = 0; at < count; ++at)
			if (left[at] != right[at])
				return lt(left[at], right[at]) ? -1 : 1;
		return 0;
	}
	static size_t __cdecl length(const E *text)
	{
		size_t count = 0;
		while (text[count] != E())
			++count;
		return count;
	}
	static E *__cdecl copy(E *to, const E *from, size_t count) { return static_cast<E *>(memcpy(to, from, count * sizeof(E))); }
	static E *__cdecl _Copy_s(E *to, size_t room, const E *from, size_t count)
	{
		if (count > room)
			_invalid_parameter_noinfo_noreturn();
		return copy(to, from, count);
	}
	static E *__cdecl move(E *to, const E *from, size_t count) { return static_cast<E *>(memmove(to, from, count * sizeof(E))); }
	static E *__cdecl _Move_s(E *to, size_t room, const E *from, size_t count)
	{
		if (count > room)
			_invalid_parameter_noinfo_noreturn();
		return move(to, from, count);
	}
	static const E *__cdecl find(const E *text, size_t count, const E &letter)
	{
		for (; count; --count, ++text)
			if (*text == letter)
				return text;
		return nullptr;
	}
	static E __cdecl to_char_type(const int_type &number) { return static_cast<E>(number); }
	static int_type __cdecl to_int_type(const E &letter) { return letters::wide(letter); }
	static bool __cdecl eq_int_type(const int_type &left, const int_type &right) { return left == right; }
	static int_type __cdecl eof() { return letters::end; }
	static int_type __cdecl not_eof(const int_type &number) { return number != letters::end ? number : int_type(!letters::end); }
};

// A place in a string, together with the string it is of.
template <class E, class T, class A>
class _String_const_iterator {
public:
	_String_const_iterator() : owner(nullptr), place(nullptr) {}
	_String_const_iterator(const E *at, const _Container_base_secure *of) : owner(of), place(at) {}

	const _Container_base_secure *owner;
	const E *place;
};

template <class E, class T, class A>
class _String_iterator : public _String_const_iterator<E, T, A> {
public:
	_String_iterator() {}
	_String_iterator(const E *at, const _Container_base_secure *of) : _String_const_iterator<E, T, A>(at, of) {}
};

template <class I>
class reverse_iterator {
public:
	explicit reverse_iterator(I at) : current(at) {}

#if RAVEN_CXX_VERSION <= 80
	const void *container = nullptr;
#endif
	I current;
};

template <class T, class A>
class _String_val : public _String_base {
public:
	_String_val(const _String_val &) = default;
	_String_val &operator=(const _String_val &) = default;

protected:
	_String_val(A of = A()) : _Alval(of) {}

	A _Alval;
};

template <class E, class T, class A>
class basic_string : public _String_val<E, A> {
public:
	struct _Size_type_nosscl {
		size_t value;
	};
	typedef _String_iterator<E, T, A> iterator;
	typedef _String_const_iterator<E, T, A> const_iterator;
	// Where a string changes was told by an iterator that may write in 2005.
#if RAVEN_CXX_VERSION <= 80
	typedef iterator position;
#else
	typedef const_iterator position;
#endif
	typedef reverse_iterator<iterator> back_iterator;
	typedef reverse_iterator<const_iterator> const_back_iterator;

	static const size_t npos;

	basic_string() { empty_text(); }
	explicit basic_string(const A &of) : _String_val<E, A>(of) { empty_text(); }
	basic_string(const basic_string &from) : _String_val<E, A>(from._Alval) { empty_text(), assign(from, 0, npos); }
	basic_string(const basic_string &from, size_t at, size_t count = npos) { empty_text(), assign(from, at, count); }
	basic_string(const basic_string &from, size_t at, size_t count, const A &of) : _String_val<E, A>(of) { empty_text(), assign(from, at, count); }
	basic_string(const E *text, size_t count) { empty_text(), assign(text, count); }
	basic_string(const E *text, size_t count, const A &of) : _String_val<E, A>(of) { empty_text(), assign(text, count); }
	basic_string(const E *text) { empty_text(), assign(text); }
	basic_string(const E *text, const A &of) : _String_val<E, A>(of) { empty_text(), assign(text); }
	basic_string(size_t count, E letter) { empty_text(), assign(count, letter); }
	basic_string(size_t count, E letter, const A &of) : _String_val<E, A>(of) { empty_text(), assign(count, letter); }
	basic_string(const E *first, const E *last) { empty_text(), assign(first, last); }
	basic_string(const_iterator first, const_iterator last) { empty_text(), assign(first, last); }
	~basic_string() { _Tidy(true, 0); }

	basic_string &operator=(const basic_string &from) { return assign(from); }
	basic_string &operator=(const E *text) { return assign(text); }
	basic_string &operator=(E letter) { return assign(1, letter); }
	basic_string &operator+=(const basic_string &from) { return append(from); }
	basic_string &operator+=(const E *text) { return append(text); }
	basic_string &operator+=(E letter) { return append(1, letter); }

	basic_string &append(const basic_string &from) { return append(from, 0, npos); }
	basic_string &append(const basic_string &from, size_t at, size_t count) { return replace(_Mysize, 0, from, at, count); }
	basic_string &append(const E *text, size_t count) { return replace(_Mysize, 0, text, count); }
	basic_string &append(const E *text) { return append(text, T::length(text)); }
	basic_string &append(size_t count, E letter) { return replace(_Mysize, 0, count, letter); }
	basic_string &append(const_iterator first, const_iterator last) { return append(first.place, _Pdif(last, first)); }
	basic_string &append(const E *first, const E *last) { return append(first, size_t(last - first)); }

	basic_string &assign(const basic_string &from) { return assign(from, 0, npos); }
	basic_string &assign(const basic_string &from, size_t at, size_t count)
	{
		count = from.rest(at, count);
		return assign(from._Myptr() + at, count);
	}
	basic_string &assign(const E *text, size_t count)
	{
		if (_Inside(text)) {
			T::move(_Myptr(), text, count);
			_Eos(count);
		} else {
			replace(0, _Mysize, text, count);
		}
		return *this;
	}
	basic_string &assign(const E *text) { return assign(text, T::length(text)); }
	basic_string &assign(size_t count, E letter) { return replace(0, _Mysize, count, letter); }
	basic_string &assign(const_iterator first, const_iterator last) { return assign(first.place, _Pdif(last, first)); }
	basic_string &assign(const E *first, const E *last) { return assign(first, size_t(last - first)); }

	basic_string &insert(size_t at, const basic_string &from) { return insert(at, from, 0, npos); }
	basic_string &insert(size_t at, const basic_string &from, size_t start, size_t count) { return replace(at, 0, from, start, count); }
	basic_string &insert(size_t at, const E *text, size_t count) { return replace(at, 0, text, count); }
	basic_string &insert(size_t at, const E *text) { return insert(at, text, T::length(text)); }
	basic_string &insert(size_t at, size_t count, E letter) { return replace(at, 0, count, letter); }
	iterator insert(position at) { return insert(at, E()); }
	iterator insert(position at, E letter)
	{
		const size_t place = from_start(at);
		insert(place, 1, letter);
		return iterator(_Myptr() + place, this);
	}
	void insert(position at, size_t count, E letter) { insert(from_start(at), count, letter); }
	void insert(position at, const_iterator first, const_iterator last) { insert(from_start(at), first.place, _Pdif(last, first)); }
	void insert(position at, const E *first, const E *last) { insert(from_start(at), first, size_t(last - first)); }

	basic_string &erase(size_t at = 0, size_t count = npos)
	{
		count = rest(at, count);
		if (count) {
			T::move(_Myptr() + at, _Myptr() + at + count, _Mysize - at - count);
			_Eos(_Mysize - count);
		}
		return *this;
	}
	iterator erase(position at)
	{
		const size_t place = from_start(at);
		erase(place, 1);
		return iterator(_Myptr() + place, this);
	}
	iterator erase(position first, position last)
	{
		const size_t place = from_start(first);
		erase(place, _Pdif(last, first));
		return iterator(_Myptr() + place, this);
	}
	void clear() { erase(begin(), end()); }

	basic_string &replace(size_t at, size_t count, const basic_string &from) { return replace(at, count, from, 0, npos); }
	basic_string &replace(size_t at, size_t count, const basic_string &from, size_t start, size_t length)
	{
		length = from.rest(start, length);
		return replace(at, count, from._Myptr() + start, length);
	}
	// The new text may be a piece of this very string.
	basic_string &replace(size_t at, size_t count, const E *text, size_t length)
	{
		count = rest(at, count);
		if (_Inside(text)) {
			const basic_string own(text, length);
			return replace(at, count, own._Myptr(), length);
		}
		E *const place = opened(at, count, length);
		if (length)
			T::copy(place, text, length);
		return *this;
	}
	basic_string &replace(size_t at, size_t count, const E *text) { return replace(at, count, text, T::length(text)); }
	basic_string &replace(size_t at, size_t count, size_t length, E letter)
	{
		count = rest(at, count);
		T::assign(opened(at, count, length), length, letter);
		return *this;
	}
	basic_string &replace(position first, position last, const basic_string &from)
	{
		return replace(from_start(first), _Pdif(last, first), from);
	}
	basic_string &replace(position first, position last, const E *text, size_t length)
	{
		return replace(from_start(first), _Pdif(last, first), text, length);
	}
	basic_string &replace(position first, position last, const E *text) { return replace(from_start(first), _Pdif(last, first), text); }
	basic_string &replace(position first, position last, size_t length, E letter)
	{
		return replace(from_start(first), _Pdif(last, first), length, letter);
	}
	basic_string &replace(position first, position last, const_iterator from, const_iterator to)
	{
		return replace(from_start(first), _Pdif(last, first), from.place, _Pdif(to, from));
	}
	basic_string &replace(position first, position last, const E *from, const E *to)
	{
		return replace(from_start(first), _Pdif(last, first), from, size_t(to - from));
	}

	iterator begin() { return iterator(_Myptr(), this); }
	const_iterator begin() const { return const_iterator(_Myptr(), this); }
	iterator end() { return iterator(_Myptr() + _Mysize, this); }
	const_iterator end() const { return const_iterator(_Myptr() + _Mysize, this); }
	back_iterator rbegin() { return back_iterator(end()); }
	const_back_iterator rbegin() const { return const_back_iterator(end()); }
	back_iterator rend() { return back_iterator(begin()); }
	const_back_iterator rend() const { return const_back_iterator(begin()); }

	E &at(size_t place)
	{
		if (place >= _Mysize)
			_String_base::_Xran();
		return _Myptr()[place];
	}
	const E &at(size_t place) const { return const_cast<basic_string *>(this)->at(place); }
	E &operator[](size_t place)
	{
		if (place > _Mysize)
			_invalid_parameter_noinfo_noreturn();
		return _Myptr()[place];
	}
	const E &operator[](size_t place) const { return const_cast<basic_string &>(*this)[place]; }
	E &operator[](_Size_type_nosscl place) { return _Myptr()[place.value]; }
	const E &operator[](_Size_type_nosscl place) const { return _Myptr()[place.value]; }

	void push_back(E letter) { append(1, letter); }
	const E *c_str() const { return _Myptr(); }
	const E *data() const { return _Myptr(); }
	size_t length() const { return _Mysize; }
	size_t size() const { return _Mysize; }
	size_t max_size() const { return this->_Alval.max_size() - 1; }
	size_t capacity() const { return _Myres; }
	bool empty() const { return !_Mysize; }
	A get_allocator() const { return this->_Alval; }

	void resize(size_t length) { resize(length, E()); }
	void resize(size_t length, E letter)
	{
		if (length <= _Mysize)
			erase(length, npos);
		else
			append(length - _Mysize, letter);
	}
	void reserve(size_t room = 0)
	{
		if (room >= _Mysize && room != _Myres) {
			const size_t length = _Mysize;
			if (_Grow(room, true))
				_Eos(length);
		}
	}

	size_t copy(E *to, size_t count, size_t at = 0) const { return _Copy_s(to, npos, count, at); }
	size_t _Copy_s(E *to, size_t room, size_t count, size_t at = 0) const
	{
		count = rest(at, count);
		T::_Copy_s(to, room, _Myptr() + at, count);
		return count;
	}
	void swap(basic_string &other)
	{
		if (this == &other)
			return;
		unsigned char kept[sizeof(_Bxty) + 2 * sizeof(size_t)];
		memcpy(kept, &_Bx, sizeof(kept));
		memcpy(&_Bx, &other._Bx, sizeof(kept));
		memcpy(&other._Bx, kept, sizeof(kept));
	}

	size_t find(const basic_string &what, size_t from = 0) const { return find(what._Myptr(), from, what._Mysize); }
	size_t find(const E *what, size_t from, size_t count) const
	{
		if (!count && from <= _Mysize)
			return from;
		for (size_t at = from; at < _Mysize && count <= _Mysize - at; ++at)
			if (!T::compare(_Myptr() + at, what, count))
				return at;
		return npos;
	}
	size_t find(const E *what, size_t from = 0) const { return find(what, from, T::length(what)); }
	size_t find(E what, size_t from = 0) const { return find(&what, from, 1); }

	size_t rfind(const basic_string &what, size_t from = npos) const { return rfind(what._Myptr(), from, what._Mysize); }
	size_t rfind(const E *what, size_t from, size_t count) const
	{
		if (count > _Mysize)
			return npos;
		for (size_t at = from < _Mysize - count ? from : _Mysize - count;; --at) {
			if (!T::compare(_Myptr() + at, what, count))
				return at;
			if (!at)
				return npos;
		}
	}
	size_t rfind(const E *what, size_t from = npos) const { return rfind(what, from, T::length(what)); }
	size_t rfind(E what, size_t from = npos) const { return rfind(&what, from, 1); }

	size_t find_first_of(const basic_string &what, size_t from = 0) const { return find_first_of(what._Myptr(), from, what._Mysize); }
	size_t find_first_of(const E *what, size_t from, size_t count) const { return count ? forward(what, from, count, true) : npos; }
	size_t find_first_of(const E *what, size_t from = 0) const { return find_first_of(what, from, T::length(what)); }
	size_t find_first_of(E what, size_t from = 0) const { return find(&what, from, 1); }
	size_t find_last_of(const basic_string &what, size_t from = npos) const { return find_last_of(what._Myptr(), from, what._Mysize); }
	size_t find_last_of(const E *what, size_t from, size_t count) const { return count ? backward(what, from, count, true) : npos; }
	size_t find_last_of(const E *what, size_t from = npos) const { return find_last_of(what, from, T::length(what)); }
	size_t find_last_of(E what, size_t from = npos) const { return rfind(&what, from, 1); }
	size_t find_first_not_of(const basic_string &what, size_t from = 0) const { return find_first_not_of(what._Myptr(), from, what._Mysize); }
	size_t find_first_not_of(const E *what, size_t from, size_t count) const { return forward(what, from, count, false); }
	size_t find_first_not_of(const E *what, size_t from = 0) const { return find_first_not_of(what, from, T::length(what)); }
	size_t find_first_not_of(E what, size_t from = 0) const { return find_first_not_of(&what, from, 1); }
	size_t find_last_not_of(const basic_string &what, size_t from = npos) const { return find_last_not_of(what._Myptr(), from, what._Mysize); }
	size_t find_last_not_of(const E *what, size_t from, size_t count) const { return backward(what, from, count, false); }
	size_t find_last_not_of(const E *what, size_t from = npos) const { return find_last_not_of(what, from, T::length(what)); }
	size_t find_last_not_of(E what, size_t from = npos) const { return find_last_not_of(&what, from, 1); }

	basic_string substr(size_t at = 0, size_t count = npos) const { return basic_string(*this, at, count); }

	int compare(const basic_string &with) const { return compare(0, _Mysize, with._Myptr(), with._Mysize); }
	int compare(size_t at, size_t count, const basic_string &with) const { return compare(at, count, with, 0, npos); }
	int compare(size_t at, size_t count, const basic_string &with, size_t start, size_t length) const
	{
		length = with.rest(start, length);
		return compare(at, count, with._Myptr() + start, length);
	}
	int compare(const E *with) const { return compare(0, _Mysize, with, T::length(with)); }
	int compare(size_t at, size_t count, const E *with) const { return compare(at, count, with, T::length(with)); }
	int compare(size_t at, size_t count, const E *with, size_t length) const
	{
		count = rest(at, count);
		const int found = T::compare(_Myptr() + at, with, count < length ? count : length);
		return found ? found : count < length ? -1 : count != length;
	}

protected:
	enum { ROOM = 16 / sizeof(E) };

	void _Chassign(size_t at, size_t count, E letter) { T::assign(_Myptr() + at, count, letter); }
	void _Copy(size_t length, size_t kept) { grow(length, kept); }
	void _Eos(size_t length)
	{
		_Mysize = length;
		_Myptr()[length] = E();
	}
	bool _Grow(size_t length, bool trim = false)
	{
		if (length > max_size())
			_String_base::_Xlen();
		if (length > _Myres)
			grow(length, _Mysize);
		else if (trim && length < ROOM)
			_Tidy(true, length < _Mysize ? length : _Mysize);
		else if (!length)
			_Eos(0);
		return length != 0;
	}
	bool _Inside(const E *text) { return text && text >= _Myptr() && text < _Myptr() + _Mysize; }
	static size_t __cdecl _Pdif(const_iterator last, const_iterator first) { return last.place ? size_t(last.place - first.place) : 0; }
	// Gives the memory back and keeps the first letters, which have room in the string itself.
	void _Tidy(bool made = false, size_t kept = 0)
	{
		if (made && _Myres >= ROOM) {
			E *const memory = _Bx._Ptr;
			if (kept)
				T::copy(_Bx._Buf, memory, kept);
			this->_Alval.deallocate(memory, _Myres + 1);
		}
		_Myres = ROOM - 1;
		_Eos(kept);
	}
	E *_Myptr() { return _Myres >= ROOM ? _Bx._Ptr : _Bx._Buf; }
	const E *_Myptr() const { return _Myres >= ROOM ? _Bx._Ptr : _Bx._Buf; }

	union _Bxty {
		E _Buf[ROOM];
		E *_Ptr;
	} _Bx;
	size_t _Mysize, _Myres;

private:
	__forceinline void empty_text()
	{
		_Myres = ROOM - 1;
		_Eos(0);
	}
	// How many letters there are from a place on, at most the number asked for.
	__forceinline size_t rest(size_t at, size_t count) const
	{
		if (at > _Mysize)
			_String_base::_Xran();
		return count < _Mysize - at ? count : _Mysize - at;
	}
	__forceinline size_t from_start(const const_iterator &at) const { return at.place ? size_t(at.place - _Myptr()) : 0; }
	__forceinline void grow(size_t length, size_t kept)
	{
		const size_t most = max_size(), half_more = _Myres + _Myres / 2;
		size_t room = length | (ROOM - 1);
		if (room > most)
			room = length;
		else if (room < half_more && _Myres <= most - _Myres / 2)
			room = half_more;
		E *const memory = this->_Alval.allocate(room + 1);
		if (kept)
			T::copy(memory, _Myptr(), kept);
		_Tidy(true, 0);
		_Bx._Ptr = memory;
		_Myres = room;
		_Eos(kept);
	}
	// Makes the hole a new piece of text goes into, whose old text is gone, and ends the string behind what follows.
	__forceinline E *opened(size_t at, size_t gone, size_t length)
	{
		const size_t after = _Mysize - at - gone;
		if (length >= npos - (_Mysize - gone))
			_String_base::_Xlen();
		const size_t whole = _Mysize - gone + length;
		if (length < gone)
			T::move(_Myptr() + at + length, _Myptr() + at + gone, after);
		if (_Grow(whole, false)) {
			if (length > gone)
				T::move(_Myptr() + at + length, _Myptr() + at + gone, after);
			_Eos(whole);
		}
		return _Myptr() + at;
	}
	__forceinline size_t forward(const E *what, size_t from, size_t count, bool wanted) const
	{
		for (size_t at = from; at < _Mysize; ++at)
			if ((T::find(what, count, _Myptr()[at]) != nullptr) == wanted)
				return at;
		return npos;
	}
	__forceinline size_t backward(const E *what, size_t from, size_t count, bool wanted) const
	{
		for (size_t at = from < _Mysize ? from + 1 : _Mysize; at; --at)
			if ((T::find(what, count, _Myptr()[at - 1]) != nullptr) == wanted)
				return at - 1;
		return npos;
	}
};

template <class E, class T, class A>
const size_t basic_string<E, T, A>::npos = size_t(-1);

#define STRINGS(E) \
	template struct __declspec(dllexport) _Allocator_base<E>; \
	template class __declspec(dllexport) allocator<E>; \
	template struct __declspec(dllexport) char_traits<E>; \
	template class __declspec(dllexport) basic_string<E, char_traits<E>, allocator<E>>;
template class __declspec(dllexport) _String_val<char, allocator<char>>;
STRINGS(char)
STRINGS(unsigned short)
STRINGS(wchar_t)

#define TEXT basic_string<E, T, A>
#define ANY_TEXT template <class E, class T, class A>

ANY_TEXT TEXT __cdecl operator+(const TEXT &left, const TEXT &right) { return TEXT(left) += right; }
ANY_TEXT TEXT __cdecl operator+(const TEXT &left, const E *right) { return TEXT(left) += right; }
ANY_TEXT TEXT __cdecl operator+(const TEXT &left, E right) { return TEXT(left) += right; }
ANY_TEXT TEXT __cdecl operator+(const E *left, const TEXT &right) { return TEXT(left) += right; }
ANY_TEXT TEXT __cdecl operator+(E left, const TEXT &right) { return TEXT(1, left) += right; }

#define COMPARED(sign) \
	ANY_TEXT bool __cdecl operator sign(const TEXT &left, const TEXT &right) { return left.compare(right) sign 0; } \
	ANY_TEXT bool __cdecl operator sign(const TEXT &left, const E *right) { return left.compare(right) sign 0; } \
	ANY_TEXT bool __cdecl operator sign(const E *left, const TEXT &right) { return 0 sign right.compare(left); }
COMPARED(==)
COMPARED(!=)
COMPARED(<)
COMPARED(<=)
COMPARED(>)
COMPARED(>=)

#define STRING_OF(E) basic_string<E, char_traits<E>, allocator<E>>
#define JOIN(E, left_type, right_type) \
	template __declspec(dllexport) STRING_OF(E) __cdecl operator+<E, char_traits<E>, allocator<E>>(left_type, right_type);
#define COMPARE(E, sign) \
	template __declspec(dllexport) bool __cdecl operator sign<E, char_traits<E>, allocator<E>>(const STRING_OF(E) &, const STRING_OF(E) &); \
	template __declspec(dllexport) bool __cdecl operator sign<E, char_traits<E>, allocator<E>>(const STRING_OF(E) &, const E *); \
	template __declspec(dllexport) bool __cdecl operator sign<E, char_traits<E>, allocator<E>>(const E *, const STRING_OF(E) &);
#define OPERATORS(E) \
	JOIN(E, const STRING_OF(E) &, const STRING_OF(E) &) \
	JOIN(E, const STRING_OF(E) &, const E *) \
	JOIN(E, const STRING_OF(E) &, E) \
	JOIN(E, const E *, const STRING_OF(E) &) \
	JOIN(E, E, const STRING_OF(E) &) \
	COMPARE(E, ==) \
	COMPARE(E, !=) \
	COMPARE(E, <) \
	COMPARE(E, <=) \
	COMPARE(E, >) \
	COMPARE(E, >=)
OPERATORS(char)
OPERATORS(unsigned short)
OPERATORS(wchar_t)

template <>
class __declspec(dllexport) allocator<void> {
public:
	allocator() throw() {}
	allocator(const allocator &) throw() {}
	allocator &operator=(const allocator &) { return *this; }
};

template <class E, class T>
class ostreambuf_iterator {
public:
	ostreambuf_iterator(const ostreambuf_iterator &) = default;

	bool failed;
	void *buffer;
};

}

// Puts letters where an iterator over a stream's buffer stands, in vc2008.cpp.
void __cdecl raven_put_letters(void *iterator, const char *letters, size_t count);
void __cdecl raven_put_letters(void *iterator, const unsigned short *letters, size_t count);
void __cdecl raven_put_letters(void *iterator, const wchar_t *letters, size_t count);

namespace std {

// The one function of this class that names an iterator over strings of the time.
template <class E, class I>
class money_put {
private:
	__declspec(dllexport) static I __cdecl _Put(I target, _String_const_iterator<E, char_traits<E>, allocator<E>> letters, size_t count)
	{
		raven_put_letters(&target, letters.place, count);
		return target;
	}
};
#define PUT_BY(E) ostreambuf_iterator<E, char_traits<E>>
#define PUT_LETTERS(E) \
	template __declspec(dllexport) PUT_BY(E) __cdecl money_put<E, PUT_BY(E)>::_Put(PUT_BY(E), \
		_String_const_iterator<E, char_traits<E>, allocator<E>>, size_t);
PUT_LETTERS(char)
PUT_LETTERS(unsigned short)
PUT_LETTERS(wchar_t)

}

#endif
