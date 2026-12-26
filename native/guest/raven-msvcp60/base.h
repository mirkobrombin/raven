/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven's msvcp60.dll, the C++ library of Visual C++ 6: what every part of it stands on. Programs reach into the objects with the code
 * their compiler put inside them, so the members are in the places Windows' library has them in, and their names are those programs
 * import. Names of the library's own start with raven. */
#pragma once

#ifndef EXPORT
#define EXPORT __declspec(dllexport)
/* A template with its body here, which a program takes from the library's own instances. */
#define EXPORT_BODY EXPORT
#else
#define EXPORT_BODY
#endif

typedef decltype(sizeof 0) size_t;
typedef decltype((char *)0 - (char *)0) ptrdiff_t;
typedef unsigned short wchar_t;
typedef int mbstate_t;
typedef __int64 fpos_t;
struct _iobuf;
typedef _iobuf FILE;
struct lconv {
	char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol, *mon_decimal_point, *mon_thousands_sep, *mon_grouping,
		*positive_sign, *negative_sign;
	char int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space, p_sign_posn, n_sign_posn;
};
struct tm {
	int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
};

extern "C" {
void *__cdecl malloc(size_t);
void __cdecl free(void *);
void *__cdecl memcpy(void *, const void *, size_t);
void *__cdecl memmove(void *, const void *, size_t);
void *__cdecl memset(void *, int, size_t);
void *__cdecl memchr(const void *, int, size_t);
int __cdecl memcmp(const void *, const void *, size_t);
size_t __cdecl strlen(const char *);
int __cdecl strcmp(const char *, const char *);
int __cdecl _snprintf(char *, size_t, const char *, ...);
double __cdecl strtod(const char *, char **);
long __cdecl strtol(const char *, char **, int);
unsigned long __cdecl strtoul(const char *, char **, int);
int *__cdecl _errno(void);
char *__cdecl setlocale(int, const char *);
lconv *__cdecl localeconv(void);
char *__cdecl _Getdays(void);
char *__cdecl _Getmonths(void);
void *__cdecl _Gettnames(void);
size_t __cdecl _Strftime(char *, size_t, const char *, const tm *, void *);
FILE *__cdecl fopen(const char *, const char *);
int __cdecl fclose(FILE *);
int __cdecl fflush(FILE *);
int __cdecl fgetc(FILE *);
int __cdecl fputc(int, FILE *);
int __cdecl ungetc(int, FILE *);
wchar_t __cdecl fgetwc(FILE *);
wchar_t __cdecl fputwc(wchar_t, FILE *);
wchar_t __cdecl ungetwc(wchar_t, FILE *);
int __cdecl fgetpos(FILE *, fpos_t *);
int __cdecl fsetpos(FILE *, const fpos_t *);
int __cdecl fseek(FILE *, long, int);
int __cdecl setvbuf(FILE *, char *, int, size_t);
FILE *__cdecl __iob_func(void);
double __cdecl atan2(double, double);
double __cdecl cos(double);
double __cdecl exp(double);
double __cdecl ldexp(double, int);
double __cdecl log(double);
double __cdecl pow(double, double);
double __cdecl sin(double);
double __cdecl sqrt(double);
double __cdecl cosh(double);
double __cdecl sinh(double);
unsigned int __cdecl ___lc_codepage_func(void);
unsigned int *__cdecl ___lc_handle_func(void);
int __stdcall MultiByteToWideChar(unsigned int, unsigned long, const char *, int, wchar_t *, int);
int __stdcall WideCharToMultiByte(unsigned int, unsigned long, const wchar_t *, int, char *, int, const char *, int *);
int __stdcall IsDBCSLeadByteEx(unsigned int, unsigned char);
int __stdcall GetStringTypeW(unsigned long, const wchar_t *, int, unsigned short *);
int __stdcall CompareStringW(unsigned int, unsigned long, const wchar_t *, int, const wchar_t *, int);
int __stdcall LCMapStringW(unsigned int, unsigned long, const wchar_t *, int, wchar_t *, int);
}

inline void *operator new(size_t, void *place) { return place; }
inline void operator delete(void *, void *) {}
void *__cdecl operator new(size_t);
void __cdecl operator delete(void *);
#ifndef _WIN64
void __cdecl operator delete(void *, size_t);
#else
void __cdecl operator delete(void *, size_t);
#endif

/* The critical section of Windows, whose inside is its own. */
struct raven_section {
	void *words[6];
};
extern "C" {
void __stdcall InitializeCriticalSection(raven_section *);
void __stdcall EnterCriticalSection(raven_section *);
void __stdcall LeaveCriticalSection(raven_section *);
void __stdcall DeleteCriticalSection(raven_section *);
}

/* What msvcrt.dll has as the base of every exception; its handlers know it by its name. */
class exception {
public:
	exception() : name(nullptr), owned(0) {}
	exception(const char *text);
	exception(const exception &other) : name(nullptr), owned(0) { *this = other; }
	exception &operator=(const exception &other);
	virtual ~exception();
	virtual const char *what() const;

private:
	const char *name;
	int owned;
};

namespace std {

typedef ptrdiff_t streamsize;
#ifdef _WIN64
typedef __int64 streamoff;
#else
typedef long streamoff;
#endif
using ::exception;

enum _Uninitialized { _Noinit };

struct nothrow_t {};
extern EXPORT const nothrow_t nothrow;

EXPORT void __cdecl _Nomemory();
EXPORT void __cdecl _Xlen();
EXPORT void __cdecl _Xran();
EXPORT bool __cdecl uncaught_exception();

/* One lock for the whole library, which a thread may take again. */
class EXPORT _Lockit {
public:
	_Lockit();
	~_Lockit();
};

template <class E>
class allocator {
public:
	typedef size_t size_type;
	E *allocate(size_type count) { return static_cast<E *>(operator new(count * sizeof(E))); }
	void deallocate(void *memory, size_type) { operator delete(memory); }
	size_type max_size() const { return size_type(-1) / sizeof(E); }
};

template <>
class EXPORT allocator<void> {};

template <class E>
struct EXPORT char_traits {};

/* The two kinds of characters differ in the type that also has room for the end of a file. */
template <class E, class I, int END>
struct raven_traits {
	static size_t length(const E *text)
	{
		size_t count = 0;
		while (text[count])
			++count;
		return count;
	}
	static int compare(const E *one, const E *two, size_t count)
	{
		for (; count; --count, ++one, ++two)
			if (*one != *two)
				return *one < *two ? -1 : 1;
		return 0;
	}
	static const E *find(const E *text, size_t count, const E &wanted)
	{
		for (; count; --count, ++text)
			if (*text == wanted)
				return text;
		return nullptr;
	}
	static E *fill(E *text, size_t count, const E &with)
	{
		const E value = with;
		for (size_t index = 0; index < count; ++index)
			text[index] = value;
		return text;
	}
};

#define TRAITS(E, I, END) \
	template <> \
	struct EXPORT char_traits<E> { \
		typedef E char_type; \
		typedef I int_type; \
		typedef raven_traits<E, I, END> own; \
		static void __cdecl assign(E &to, const E &from) { to = from; } \
		static bool __cdecl eq(const E &one, const E &two) { return one == two; } \
		static bool __cdecl lt(const E &one, const E &two) { return one < two; } \
		static int __cdecl compare(const E *one, const E *two, size_t count) { return own::compare(one, two, count); } \
		static size_t __cdecl length(const E *text) { return own::length(text); } \
		static E *__cdecl copy(E *to, const E *from, size_t count) { return static_cast<E *>(memcpy(to, from, count * sizeof(E))); } \
		static const E *__cdecl find(const E *text, size_t count, const E &wanted) { return own::find(text, count, wanted); } \
		static E *__cdecl move(E *to, const E *from, size_t count) { return static_cast<E *>(memmove(to, from, count * sizeof(E))); } \
		static E *__cdecl assign(E *text, size_t count, const E &with) { return own::fill(text, count, with); } \
		static E __cdecl to_char_type(const I &value) { return E(value); } \
		static I __cdecl to_int_type(const E &value); \
		static bool __cdecl eq_int_type(const I &one, const I &two) { return one == two; } \
		static I __cdecl eof() { return I(END); } \
		static I __cdecl not_eof(const I &value) { return value != eof() ? value : I(!eof()); } \
	};

TRAITS(char, int, -1)
TRAITS(wchar_t, wchar_t, -1)
#undef TRAITS
inline int char_traits<char>::to_int_type(const char &value) { return static_cast<unsigned char>(value); }
inline wchar_t char_traits<wchar_t>::to_int_type(const wchar_t &value) { return value; }

struct input_iterator_tag {};
struct output_iterator_tag {};
struct random_access_iterator_tag {};
template <class C, class T, class D>
struct iterator {};

template <class I, class T, class R, class P, class D>
class reverse_iterator : public iterator<random_access_iterator_tag, T, D> {
public:
	explicit reverse_iterator(I at) : current(at) {}
	I base() const { return current; }

protected:
	I current;
};

}
