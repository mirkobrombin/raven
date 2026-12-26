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

class EXPORT streambuf {
public:
	virtual ~streambuf();
	int in_avail() const;
	int out_waiting() const;
	int sgetc();
	int snextc();
	int sbumpc();
	void stossc();
	int sputbackc(char);
	int sputc(int);
	int sputn(const char *, int);
	int sgetn(char *, int);
	virtual int sync();
	virtual streambuf *setbuf(char *, int);
	virtual streampos seekoff(streamoff, ios::seek_dir, int = ios::in | ios::out);
	virtual streampos seekpos(streampos, int = ios::in | ios::out);
	virtual int xsputn(const char *, int);
	virtual int xsgetn(char *, int);
	virtual int overflow(int = EOF) = 0;
	virtual int underflow() = 0;
	virtual int pbackfail(int);
	void dbp();
	void setlock();
	void clrlock();
	void lock();
	void unlock();
	streambuf(const streambuf &);
	streambuf &operator=(const streambuf &);

protected:
	streambuf();
	streambuf(char *, int);
	char *base() const;
	char *ebuf() const;
	char *pbase() const;
	char *pptr() const;
	char *epptr() const;
	char *eback() const;
	char *gptr() const;
	char *egptr() const;
	int blen() const;
	void setp(char *, char *);
	void setg(char *, char *, char *);
	void pbump(int);
	void gbump(int);
	void setb(char *, char *, int = 0);
	int unbuffered() const;
	void unbuffered(int);
	int allocate();
	virtual int doallocate();
	_CRT_CRITICAL_SECTION *lockptr();

	int owned_, unbuffered_, kept_;
	char *base_, *base_end_, *put_first_, *put_, *put_end_, *get_first_, *get_, *get_end_;
	int unlocked_;
	_CRT_CRITICAL_SECTION section_;
	friend class ios;
};

class EXPORT filebuf : public streambuf {
public:
	enum { raven_closed = -1 };
	static const int openprot, sh_none, sh_read, sh_write, binary, text;

	filebuf();
	filebuf(int);
	filebuf(int, char *, int);
	filebuf(const filebuf &);
	filebuf &operator=(const filebuf &);
	virtual ~filebuf();
	filebuf *attach(int);
	int fd() const;
	int is_open() const;
	filebuf *open(const char *, int, int = openprot);
	filebuf *close();
	int setmode(int = text);
	virtual int overflow(int = EOF);
	virtual int underflow();
	virtual streambuf *setbuf(char *, int);
	virtual streampos seekoff(streamoff, ios::seek_dir, int);
	virtual int sync();

private:
	int file_, raven_opened_;
};

class EXPORT strstreambuf : public streambuf {
public:
	strstreambuf();
	strstreambuf(int);
	strstreambuf(char *, int, char * = nullptr);
	strstreambuf(unsigned char *, int, unsigned char * = nullptr);
	strstreambuf(void *(__cdecl *)(long), void(__cdecl *)(void *));
	strstreambuf(const strstreambuf &);
	strstreambuf &operator=(const strstreambuf &);
	virtual ~strstreambuf();
	void freeze(int = 1);
	char *str();
	virtual int overflow(int);
	virtual int underflow();
	virtual streambuf *setbuf(char *, int);
	virtual streampos seekoff(streamoff, ios::seek_dir, int);
	virtual int sync();

protected:
	virtual int doallocate();

private:
	void _init(char *, int, char *);

	int growing_, growth_, spare_, constant_;
	void *(__cdecl *allocate_)(long);
	void(__cdecl *release_)(void *);
};

class EXPORT stdiobuf : public streambuf {
public:
	stdiobuf(FILE *);
	stdiobuf(const stdiobuf &);
	stdiobuf &operator=(const stdiobuf &);
	virtual ~stdiobuf();
	FILE *stdiofile();
	int setrwbuf(int, int);
	virtual int pbackfail(int);
	virtual int overflow(int = EOF);
	virtual int underflow();
	virtual streampos seekoff(streamoff, ios::seek_dir, int);
	virtual int sync();

private:
	FILE *stream_;
};

class EXPORT istream : virtual public ios {
public:
	istream(streambuf *);
	virtual ~istream();
	int ipfx(int = 0);
	void isfx();
	istream &operator>>(istream &(__cdecl *)(istream &));
	istream &operator>>(ios &(__cdecl *)(ios &));
	istream &operator>>(char *);
	istream &operator>>(unsigned char *);
	istream &operator>>(signed char *);
	istream &operator>>(char &);
	istream &operator>>(unsigned char &);
	istream &operator>>(signed char &);
	istream &operator>>(short &);
	istream &operator>>(unsigned short &);
	istream &operator>>(int &);
	istream &operator>>(unsigned int &);
	istream &operator>>(long &);
	istream &operator>>(unsigned long &);
	istream &operator>>(float &);
	istream &operator>>(double &);
	istream &operator>>(long double &);
	istream &operator>>(streambuf *);
	int get();
	istream &get(char *, int, char = '\n');
	istream &get(unsigned char *, int, char = '\n');
	istream &get(signed char *, int, char = '\n');
	istream &get(char &);
	istream &get(unsigned char &);
	istream &get(signed char &);
	istream &get(streambuf &, char = '\n');
	istream &getline(char *, int, char = '\n');
	istream &getline(unsigned char *, int, char = '\n');
	istream &getline(signed char *, int, char = '\n');
	istream &ignore(int = 1, int = EOF);
	istream &read(char *, int);
	istream &read(unsigned char *, int);
	istream &read(signed char *, int);
	int gcount() const;
	int peek();
	istream &putback(char);
	int sync();
	istream &seekg(streampos);
	istream &seekg(streamoff, ios::seek_dir);
	streampos tellg();
	void eatwhite();

protected:
	istream();
	istream(const istream &);
	istream &operator=(streambuf *);
	istream &operator=(const istream &);
	istream &get(char *, int, int);

private:
	int getint(char *);
	int getdouble(char *, int);

	int delimiter_, count_;
};

class EXPORT ostream : virtual public ios {
public:
	ostream(streambuf *);
	virtual ~ostream();
	ostream &flush();
	int opfx();
	void osfx();
	ostream &operator<<(ostream &(__cdecl *)(ostream &));
	ostream &operator<<(ios &(__cdecl *)(ios &));
	ostream &operator<<(const char *);
	ostream &operator<<(const unsigned char *);
	ostream &operator<<(const signed char *);
	ostream &operator<<(char);
	ostream &operator<<(unsigned char);
	ostream &operator<<(signed char);
	ostream &operator<<(short);
	ostream &operator<<(unsigned short);
	ostream &operator<<(int);
	ostream &operator<<(unsigned int);
	ostream &operator<<(long);
	ostream &operator<<(unsigned long);
	ostream &operator<<(float);
	ostream &operator<<(double);
	ostream &operator<<(long double);
	ostream &operator<<(const void *);
	ostream &operator<<(streambuf *);
	ostream &put(char);
	ostream &put(unsigned char);
	ostream &put(signed char);
	ostream &write(const char *, int);
	ostream &write(const unsigned char *, int);
	ostream &write(const signed char *, int);
	ostream &seekp(streampos);
	ostream &seekp(streamoff, ios::seek_dir);
	streampos tellp();

protected:
	ostream();
	ostream(const ostream &);
	ostream &operator=(streambuf *);
	ostream &operator=(const ostream &);

private:
	ostream &writepad(const char *, const char *);
	void raven_fraction(double, int);

	int spare_;
};

class EXPORT iostream : public istream, public ostream {
public:
	iostream(streambuf *);
	virtual ~iostream();

protected:
	iostream();
	iostream(const iostream &);
	iostream &operator=(streambuf *);
	iostream &operator=(iostream &);
};

class EXPORT istream_withassign : public istream {
public:
	istream_withassign();
	istream_withassign(streambuf *);
	istream_withassign(const istream_withassign &);
	virtual ~istream_withassign();
	istream &operator=(const istream &);
	istream &operator=(streambuf *);
	istream_withassign &operator=(const istream_withassign &);
};

class EXPORT ostream_withassign : public ostream {
public:
	ostream_withassign();
	ostream_withassign(streambuf *);
	ostream_withassign(const ostream_withassign &);
	virtual ~ostream_withassign();
	ostream &operator=(const ostream &);
	ostream &operator=(streambuf *);
	ostream_withassign &operator=(const ostream_withassign &);
};

/* The three streams over files differ only in what they read or write. */
#define RAVEN_FILE_STREAM(NAME, BASE, ASSIGNED, MODE) \
	class EXPORT NAME : public BASE { \
	public: \
		NAME(); \
		NAME(const char *, int MODE, int = filebuf::openprot); \
		NAME(int); \
		NAME(int, char *, int); \
		NAME(const NAME &); \
		NAME &operator=(ASSIGNED); \
		virtual ~NAME(); \
		streambuf *setbuf(char *, int); \
		filebuf *rdbuf() const; \
		void attach(int); \
		int fd() const; \
		int is_open() const; \
		void open(const char *, int MODE, int = filebuf::openprot); \
		void close(); \
		int setmode(int = filebuf::text); \
	};
RAVEN_FILE_STREAM(ifstream, istream, const ifstream &, = ios::in)
RAVEN_FILE_STREAM(ofstream, ostream, const ofstream &, = ios::out)
RAVEN_FILE_STREAM(fstream, iostream, fstream &, )
#undef RAVEN_FILE_STREAM

class EXPORT istrstream : public istream {
public:
	istrstream(char *);
	istrstream(char *, int);
	istrstream(const istrstream &);
	istrstream &operator=(const istrstream &);
	virtual ~istrstream();
	strstreambuf *rdbuf() const;
	char *str();
};

class EXPORT ostrstream : public ostream {
public:
	ostrstream();
	ostrstream(char *, int, int = ios::out);
	ostrstream(const ostrstream &);
	ostrstream &operator=(const ostrstream &);
	virtual ~ostrstream();
	int pcount() const;
	strstreambuf *rdbuf() const;
	char *str();
};

class EXPORT strstream : public iostream {
public:
	strstream();
	strstream(char *, int, int);
	strstream(const strstream &);
	strstream &operator=(strstream &);
	virtual ~strstream();
	int pcount() const;
	strstreambuf *rdbuf() const;
	char *str();
};

class EXPORT stdiostream : public iostream {
public:
	stdiostream(FILE *);
	stdiostream(const stdiostream &);
	stdiostream &operator=(stdiostream &);
	virtual ~stdiostream();
	stdiobuf *rdbuf() const;
};

class EXPORT Iostream_init {
public:
	Iostream_init();
	Iostream_init(ios &, int = 0);
	~Iostream_init();
	Iostream_init &operator=(const Iostream_init &);
};

class EXPORT exception {
public:
	exception();
	exception(const char *const &);
	exception(const exception &);
	exception &operator=(const exception &);
	virtual ~exception();
	virtual const char *what() const;

private:
	const char *name_;
	int owned_;
};

class EXPORT logic_error : public exception {
public:
	logic_error(const char *const &);
	logic_error(const logic_error &);
	logic_error(logic_error &&);
	logic_error &operator=(const logic_error &);
	logic_error &operator=(logic_error &&);
	virtual ~logic_error();
};

extern EXPORT istream_withassign cin;
extern EXPORT ostream_withassign cout, cerr, clog;
EXPORT ostream &__cdecl flush(ostream &);
EXPORT ostream &__cdecl endl(ostream &);
EXPORT ostream &__cdecl ends(ostream &);
EXPORT istream &__cdecl ws(istream &);
EXPORT ios &__cdecl dec(ios &);
EXPORT ios &__cdecl hex(ios &);
EXPORT ios &__cdecl oct(ios &);
