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
