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
