// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What msvcp90.dll and msvcp80.dll have and msvcp100.dll does not: the classes of files, texts, money and messages, which programs of that time
// imported whole, and the functions that hand out the library's variables. strings2008.cpp has the strings themselves.

#if RAVEN_CXX_VERSION <= 90

#include <complex>
#include <fstream>
#include <iostream>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <strstream>
#include <Windows.h>

// The runtime of the time went on after telling the program of an argument that cannot be, which the library's own checks never do.
extern "C" {

__declspec(dllimport) void __cdecl _invalid_parameter_noinfo(void);

__declspec(noreturn) void __cdecl raven_stopped_argument(void)
{
	_invalid_parameter_noinfo();
	abort();
}

#ifdef _WIN64
#pragma comment(linker, "/alternatename:_invalid_parameter_noinfo_noreturn=raven_stopped_argument")
extern const void *const __imp__invalid_parameter_noinfo_noreturn = reinterpret_cast<const void *>(raven_stopped_argument);
#else
#pragma comment(linker, "/alternatename:__invalid_parameter_noinfo_noreturn=_raven_stopped_argument")
extern const void *const _imp___invalid_parameter_noinfo_noreturn = reinterpret_cast<const void *>(raven_stopped_argument);
#endif
}

__declspec(noreturn) void __cdecl raven_string_too_long()
{
	throw std::length_error("string too long");
}

__declspec(noreturn) void __cdecl raven_string_place()
{
	throw std::out_of_range("invalid string position");
}

__declspec(noreturn) void __cdecl raven_string_argument()
{
	throw std::invalid_argument("invalid string argument");
}

// The numbers the functions on complex numbers kept, which programs that had those functions in line read from the library.
#define ALSO_NAMED(name, function) __pragma(comment(linker, "/alternatename:" name "=" function))
extern "C" {

extern const float raven_log_low_f = 1.42860677e-06F;
extern const double raven_log_low = 1.4286068203094173e-06;
extern const float raven_log_high_f = 0.693145752F;
extern const double raven_log_high = 0.693145751953125;
extern const float raven_silver_high_f = 2.41421342F;
extern const double raven_silver_high = 2.4142134189605713;
extern const float raven_silver_low_f = 1.43412521e-07F;
extern const double raven_silver_low = 1.434125237597392e-07;
extern const float raven_root_f = 1.41421354F;
extern const double raven_root = 1.4142135623730951;

__declspec(noreturn) void __cdecl raven_letter_place()
{
	throw std::out_of_range("out of range in ctype<T>");
}

}

#ifdef _WIN64
ALSO_NAMED("?_Cl@?5???$log@M@std@@YA?AV?$complex@M@1@AEBV21@@Z@4MB", "raven_log_low_f")
ALSO_NAMED("?_Cl@?5???$log@N@std@@YA?AV?$complex@N@1@AEBV21@@Z@4NB", "raven_log_low")
ALSO_NAMED("?_Cm@?5???$log@M@std@@YA?AV?$complex@M@1@AEBV21@@Z@4MB", "raven_log_high_f")
ALSO_NAMED("?_Cm@?5???$log@N@std@@YA?AV?$complex@N@1@AEBV21@@Z@4NB", "raven_log_high")
ALSO_NAMED("?_Oneplusroot2high@?CA@???$_Fabs@M@std@@YAMAEBV?$complex@M@1@PEAH@Z@4MB", "raven_silver_high_f")
ALSO_NAMED("?_Oneplusroot2high@?CA@???$_Fabs@N@std@@YANAEBV?$complex@N@1@PEAH@Z@4NB", "raven_silver_high")
ALSO_NAMED("?_Oneplusroot2low@?CA@???$_Fabs@M@std@@YAMAEBV?$complex@M@1@PEAH@Z@4MB", "raven_silver_low_f")
ALSO_NAMED("?_Oneplusroot2low@?CA@???$_Fabs@N@std@@YANAEBV?$complex@N@1@PEAH@Z@4NB", "raven_silver_low")
ALSO_NAMED("?_Root2@?CA@???$_Fabs@M@std@@YAMAEBV?$complex@M@1@PEAH@Z@4MB", "raven_root_f")
ALSO_NAMED("?_Root2@?CA@???$_Fabs@N@std@@YANAEBV?$complex@N@1@PEAH@Z@4NB", "raven_root")
ALSO_NAMED("?_Xran@ctype_base@std@@KAXXZ", "raven_letter_place")
ALSO_NAMED("?table@?$ctype@D@std@@IEBAPEBFXZ", "?table@?$ctype@D@std@@QEBAPEBFXZ")
ALSO_NAMED("?classic_table@?$ctype@D@std@@KAPEBFXZ", "?classic_table@?$ctype@D@std@@SAPEBFXZ")
#else
ALSO_NAMED("?_Cl@?5???$log@N@std@@YA?AV?$complex@N@1@ABV21@@Z@4NB", "_raven_log_low")
ALSO_NAMED("?_Oneplusroot2low@?CA@???$_Fabs@N@std@@YANABV?$complex@N@1@PAH@Z@4NB", "_raven_silver_low")
ALSO_NAMED("?_Root2@?CA@???$_Fabs@N@std@@YANABV?$complex@N@1@PAH@Z@4NB", "_raven_root")
ALSO_NAMED("?_Xran@ctype_base@std@@KAXXZ", "_raven_letter_place")
ALSO_NAMED("?table@?$ctype@D@std@@IBEPBFXZ", "?table@?$ctype@D@std@@QBEPBFXZ")
ALSO_NAMED("?classic_table@?$ctype@D@std@@KAPBFXZ", "?classic_table@?$ctype@D@std@@SAPBFXZ")
#endif

template <class E>
static void put_letters(void *iterator, const E *letters, size_t count)
{
	auto &place = *static_cast<std::ostreambuf_iterator<E> *>(iterator);
	for (; count; --count)
		*place++ = *letters++;
}

void __cdecl raven_put_letters(void *iterator, const char *letters, size_t count) { put_letters(iterator, letters, count); }
void __cdecl raven_put_letters(void *iterator, const unsigned short *letters, size_t count) { put_letters(iterator, letters, count); }
void __cdecl raven_put_letters(void *iterator, const wchar_t *letters, size_t count) { put_letters(iterator, letters, count); }

namespace stdext {

// What programs without exceptions threw: they are told through a function of their own class.
class exception {
public:
	virtual ~exception();
	virtual const char *__CLR_OR_THIS_CALL what() const;

protected:
	virtual void __CLR_OR_THIS_CALL _Doraise() const;
	friend void __cdecl raise(const exception &error) { error._Doraise(); }
};

}

namespace std {

OLDER_EXPORT void __cdecl _Throw(const stdext::exception &error)
{
	raise(error);
	abort();
}

#if RAVEN_CXX_VERSION <= 80
void __cdecl locale::facet::facet_Register(facet *made)
{
	_Facet_Register(made);
}

// The names with one line more. The linker for 32-bit code tells the two kinds apart only when both are functions.
extern "C" double __cdecl _Stodx(const char *, char **, long, int *) noexcept;
extern "C" float __cdecl _Stofx(const char *, char **, long, int *) noexcept;
extern "C" long double __cdecl _Stoldx(const char *, char **, long, int *) noexcept;

extern "C" _CRTIMP2_PURE double __cdecl __Stodx(const char *text, char **end, long power, int *error)
{
	return _Stodx(text, end, power, error);
}

extern "C" _CRTIMP2_PURE float __cdecl __Stofx(const char *text, char **end, long power, int *error)
{
	return _Stofx(text, end, power, error);
}

extern "C" _CRTIMP2_PURE long double __cdecl __Stoldx(const char *text, char **end, long power, int *error)
{
	return _Stoldx(text, end, power, error);
}
#endif

template <class E, class T>
basic_istream<E, T> &__cdecl operator>>(basic_istream<E, T> &stream, E *text)
{
	const typename basic_istream<E, T>::sentry ready(stream);
	ios_base::iostate state = ios_base::goodbit;
	E *place = text;
	if (ready) {
		try {
			const auto &kinds = use_facet<ctype<E>>(stream.getloc());
			const streamsize width = stream.width();
			auto letter = stream.rdbuf()->sgetc();
			for (streamsize left = width > 0 ? width - 1 : (numeric_limits<streamsize>::max)(); left > 0; --left, letter = stream.rdbuf()->snextc()) {
				if (T::eq_int_type(T::eof(), letter)) {
					state |= ios_base::eofbit;
					break;
				}
				const E one = T::to_char_type(letter);
				if (kinds.is(ctype_base::space, one) || one == E())
					break;
				*place++ = one;
			}
		} catch (...) {
			stream.setstate(ios_base::badbit, true);
		}
	}
	*place = E();
	stream.width(0);
	if (place == text)
		state |= ios_base::failbit;
	stream.setstate(state);
	return stream;
}

template <class T>
basic_istream<char, T> &__cdecl operator>>(basic_istream<char, T> &stream, signed char *text)
{
	return stream >> reinterpret_cast<char *>(text);
}

template <class T>
basic_istream<char, T> &__cdecl operator>>(basic_istream<char, T> &stream, unsigned char *text)
{
	return stream >> reinterpret_cast<char *>(text);
}

template class OLDER_EXPORT _Locbase<int>;

#define FACETS(E) \
	template class OLDER_EXPORT _Mpunct<E>; \
	template class OLDER_EXPORT moneypunct<E, true>; \
	template class OLDER_EXPORT moneypunct<E, false>; \
	template class OLDER_EXPORT numpunct<E>; \
	template class OLDER_EXPORT collate<E>; \
	template class OLDER_EXPORT messages<E>; \
	template class OLDER_EXPORT money_get<E>; \
	template class OLDER_EXPORT money_put<E>;
#define FILES(E) \
	template class OLDER_EXPORT basic_filebuf<E>; \
	template class OLDER_EXPORT basic_ifstream<E>; \
	template class OLDER_EXPORT basic_ofstream<E>; \
	template class OLDER_EXPORT basic_fstream<E>;
#define TEXTS(E) \
	template class OLDER_EXPORT basic_stringbuf<E>; \
	template class OLDER_EXPORT basic_istringstream<E>; \
	template class OLDER_EXPORT basic_ostringstream<E>; \
	template class OLDER_EXPORT basic_stringstream<E>;
#define TEXT_OF(E) basic_string<E, char_traits<E>, allocator<E>>
#define STREAMED(E) \
	template OLDER_EXPORT basic_istream<E> &__cdecl operator>><E, char_traits<E>>(basic_istream<E> &, E &); \
	template OLDER_EXPORT basic_istream<E> &__cdecl operator>><E, char_traits<E>>(basic_istream<E> &, E *); \
	template OLDER_EXPORT basic_istream<E> &__cdecl operator>><E, char_traits<E>, allocator<E>>(basic_istream<E> &, TEXT_OF(E) &); \
	template OLDER_EXPORT basic_ostream<E> &__cdecl operator<<<E, char_traits<E>, allocator<E>>(basic_ostream<E> &, const TEXT_OF(E) &); \
	template OLDER_EXPORT basic_istream<E> &__cdecl getline<E, char_traits<E>, allocator<E>>(basic_istream<E> &, TEXT_OF(E) &); \
	template OLDER_EXPORT basic_istream<E> &__cdecl getline<E, char_traits<E>, allocator<E>>(basic_istream<E> &, TEXT_OF(E) &, const E);
#define EVERY(E) \
	FACETS(E) \
	FILES(E) \
	TEXTS(E) \
	STREAMED(E)
EVERY(char)
EVERY(unsigned short)
EVERY(wchar_t)

#define WRITTEN(E) \
	template OLDER_EXPORT basic_ostream<E> &__cdecl operator<<<E, char_traits<E>>(basic_ostream<E> &, E); \
	template OLDER_EXPORT basic_ostream<E> &__cdecl operator<<<E, char_traits<E>>(basic_ostream<E> &, const E *);
WRITTEN(unsigned short)
WRITTEN(wchar_t)
template OLDER_EXPORT ostream &__cdecl operator<<<char_traits<char>>(ostream &, char);
template OLDER_EXPORT ostream &__cdecl operator<<<char_traits<char>>(ostream &, signed char);
template OLDER_EXPORT ostream &__cdecl operator<<<char_traits<char>>(ostream &, unsigned char);
template OLDER_EXPORT ostream &__cdecl operator<<<char_traits<char>>(ostream &, const char *);
template OLDER_EXPORT ostream &__cdecl operator<<<char_traits<char>>(ostream &, const signed char *);
template OLDER_EXPORT ostream &__cdecl operator<<<char_traits<char>>(ostream &, const unsigned char *);
template OLDER_EXPORT istream &__cdecl operator>><char_traits<char>>(istream &, signed char &);
template OLDER_EXPORT istream &__cdecl operator>><char_traits<char>>(istream &, unsigned char &);
template OLDER_EXPORT istream &__cdecl operator>><char_traits<char>>(istream &, signed char *);
template OLDER_EXPORT istream &__cdecl operator>><char_traits<char>>(istream &, unsigned char *);

template <class N>
complex<N> __cdecl pow(const complex<N> &value, int power)
{
	complex<N> square = value, made(1);
	for (unsigned left = power < 0 ? 0u - power : power; left; left >>= 1) {
		if (left & 1)
			made *= square;
		if (left > 1)
			square *= square;
	}
	return power < 0 ? complex<N>(1) / made : made;
}
