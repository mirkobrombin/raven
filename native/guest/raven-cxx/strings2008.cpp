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
