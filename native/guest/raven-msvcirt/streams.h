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

/* The state every stream shares; the streams have it once however many ways they come from it. */
class EXPORT ios {
public:
	enum io_state { goodbit = 0, eofbit = 1, failbit = 2, badbit = 4 };
	enum open_mode { in = 1, out = 2, ate = 4, app = 8, trunc = 0x10, nocreate = 0x20, noreplace = 0x40, binary = 0x80 };
	enum seek_dir { beg, cur, end };
	enum { skipws = 1, left = 2, right = 4, internal = 8, dec = 0x10, oct = 0x20, hex = 0x40, showbase = 0x80, showpoint = 0x100,
		uppercase = 0x200, showpos = 0x400, scientific = 0x800, fixed = 0x1000, unitbuf = 0x2000, stdio = 0x4000 };
	static const long basefield, adjustfield, floatfield;

	ios(streambuf *);
	virtual ~ios();
	long flags() const;
	long flags(long);
	long setf(long);
	long setf(long, long);
	long unsetf(long);
	int width() const;
	int width(int);
	ostream *tie(ostream *);
	ostream *tie() const;
	char fill() const;
	char fill(char);
	int precision(int);
	int precision() const;
	int rdstate() const;
	void clear(int = 0);
	operator void *() const;
	int operator!() const;
	int good() const;
	int eof() const;
	int fail() const;
	int bad() const;
	streambuf *rdbuf() const;
	long &iword(int) const;
	void *&pword(int) const;
	static long __cdecl bitalloc();
	static int __cdecl xalloc();
	static void __cdecl sync_with_stdio();
	void __cdecl setlock();
	void __cdecl clrlock();
	void __cdecl lock();
	void __cdecl unlock();
	void __cdecl lockbuf();
	void __cdecl unlockbuf();
	int delbuf() const;
	void delbuf(int);

protected:
	ios();
	ios(const ios &);
	ios &operator=(const ios &);
	void init(streambuf *);
	void assign_default();
	static void __cdecl lockc();
	static void __cdecl unlockc();
	_CRT_CRITICAL_SECTION *lockptr();

	streambuf *buffer_;
	int state_, given_[4], owned_;
	ostream *tied_;
	long flags_;
	int precision_;
	char fill_;
	int width_, unlocked_;
	_CRT_CRITICAL_SECTION section_;

private:
	static long x_maxbit;
	static int x_curindex, sunk_with_stdio, fLockcInit;
	static long x_statebuf[];
	static _CRT_CRITICAL_SECTION x_lockc;
	friend class raven_streams;
	friend class streambuf;
	friend class istream;
	friend class ostream;
	friend class stdiostream;
};
