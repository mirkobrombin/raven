/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven's msvcirt.dll, the streams of C++ from before the standard library, which programs of Visual C++ 4 to 6 reach by including
 * iostream.h. Those programs carry inline code that reads the objects themselves, so the members are in the places Windows' library has
 * them in, and their names are those programs import. Names of the library's own start with raven. */
#pragma once

#ifndef EXPORT
#define EXPORT __declspec(dllexport)
#endif

typedef decltype(sizeof 0) size_t;
typedef decltype((char *)0 - (char *)0) ptrdiff_t;
struct _iobuf;
typedef _iobuf FILE;

/* What the system calls CRITICAL_SECTION, under the name the library's own symbols spell. */
struct _CRT_CRITICAL_SECTION {
	void *debug;
	long count, recursion;
	void *owner, *semaphore, *spins;
};

extern "C" {
void *__cdecl malloc(size_t);
void __cdecl free(void *);
void *__cdecl memcpy(void *, const void *, size_t);
void *__cdecl memmove(void *, const void *, size_t);
void *__cdecl memset(void *, int, size_t);
size_t __cdecl strlen(const char *);
int __cdecl _snprintf(char *, size_t, const char *, ...);
double __cdecl atof(const char *);
long __cdecl strtol(const char *, char **, int);
unsigned long __cdecl strtoul(const char *, char **, int);
int *__cdecl _errno(void);
int __cdecl isspace(int);
int __cdecl _sopen(const char *, int, int, ...);
int __cdecl _close(int);
int __cdecl _read(int, void *, unsigned int);
int __cdecl _write(int, const void *, unsigned int);
long __cdecl _lseek(int, long, int);
int __cdecl _setmode(int, int);
int __cdecl fflush(FILE *);
int __cdecl fgetc(FILE *);
int __cdecl fputc(int, FILE *);
int __cdecl ungetc(int, FILE *);
int __cdecl fseek(FILE *, long, int);
long __cdecl ftell(FILE *);
FILE *__cdecl __iob_func(void);
__declspec(dllimport) void __stdcall InitializeCriticalSection(_CRT_CRITICAL_SECTION *);
__declspec(dllimport) void __stdcall DeleteCriticalSection(_CRT_CRITICAL_SECTION *);
__declspec(dllimport) void __stdcall EnterCriticalSection(_CRT_CRITICAL_SECTION *);
__declspec(dllimport) void __stdcall LeaveCriticalSection(_CRT_CRITICAL_SECTION *);
}

void *__cdecl operator new(size_t);
void *__cdecl operator new[](size_t);
void __cdecl operator delete(void *);
void __cdecl operator delete(void *, size_t);

#ifndef EOF
#define EOF (-1)
#endif

typedef long streampos;
typedef long streamoff;
class streambuf;
class ostream;
