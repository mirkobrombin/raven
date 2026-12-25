/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The state all old streams share, and their classes: which buffer each stands on. */
#include "streams.h"

const long ios::basefield = ios::dec | ios::oct | ios::hex, ios::adjustfield = ios::left | ios::right | ios::internal,
	ios::floatfield = ios::scientific | ios::fixed;
enum { OWN_NUMBERS = 8, LAST_OWN_FLAG = 0x8000, ORDINARY_PRECISION = 6 };
long ios::x_maxbit = LAST_OWN_FLAG;
int ios::x_curindex = -1, ios::sunk_with_stdio, ios::fLockcInit;
long ios::x_statebuf[OWN_NUMBERS + 1];
_CRT_CRITICAL_SECTION ios::x_lockc;

alignas(16) static char standard_files[4][sizeof(filebuf)];

/* The buffers of the four standard streams are part of the library, and a program may put them back later. */
static void raven_discard(streambuf *buffer)
{
	const char *const place = reinterpret_cast<const char *>(buffer);
	if (place < standard_files[0] || place >= standard_files[4])
		delete buffer;
}

ios::ios()
	: buffer_(nullptr), state_(badbit), given_{}, owned_(0), tied_(nullptr), flags_(0), precision_(ORDINARY_PRECISION), fill_(' '), width_(0), unlocked_(-1)
{
	InitializeCriticalSection(&section_);
	++fLockcInit;
}

ios::ios(streambuf *buffer) : ios()
{
	buffer_ = buffer;
	state_ = buffer ? goodbit : badbit;
}

ios::ios(const ios &other) : ios()
{
	*this = other;
}

/* What the other shows of itself, but not its buffer. */
ios &ios::operator=(const ios &other)
{
	tied_ = other.tied_;
	flags_ = other.flags_;
	precision_ = other.precision_;
	fill_ = other.fill_;
	width_ = other.width_;
	state_ = other.state_;
	if (!buffer_)
		state_ |= badbit;
	return *this;
}

ios::~ios()
{
	--fLockcInit;
	if (owned_)
		raven_discard(buffer_);
	buffer_ = nullptr;
	state_ = badbit;
	DeleteCriticalSection(&section_);
}

void ios::init(streambuf *buffer)
{
	if (owned_ && buffer_ != buffer)
		raven_discard(buffer_);
	buffer_ = buffer;
	if (buffer)
		state_ &= ~badbit;
	else
		state_ |= badbit;
}

void ios::assign_default()
{
	if (owned_) {
		raven_discard(buffer_);
		buffer_ = nullptr;
	}
	state_ = badbit;
	owned_ = 0;
	tied_ = nullptr;
	flags_ = 0;
	precision_ = ORDINARY_PRECISION;
	fill_ = ' ';
	width_ = 0;
}

long ios::flags() const { return flags_; }
long ios::flags(long flags)
{
	const long before = flags_;
	flags_ = flags;
	return before;
}
long ios::setf(long flags)
{
	const long before = flags_;
	lock();
	flags_ |= flags;
	unlock();
	return before;
}
long ios::setf(long flags, long among)
{
	const long before = flags_;
	lock();
	flags_ = (flags_ & ~among) | (flags & among);
	unlock();
	return before;
}
long ios::unsetf(long flags)
{
	const long before = flags_;
	lock();
	flags_ &= ~flags;
	unlock();
	return before;
}
int ios::width() const { return width_; }
int ios::width(int width)
{
	const int before = width_;
	width_ = width;
	return before;
}
ostream *ios::tie() const { return tied_; }
ostream *ios::tie(ostream *other)
{
	ostream *const before = tied_;
	tied_ = other;
	return before;
}
char ios::fill() const { return fill_; }
char ios::fill(char letter)
{
	const char before = fill_;
	fill_ = letter;
	return before;
}
int ios::precision() const { return precision_; }
int ios::precision(int digits)
{
	const int before = precision_;
	precision_ = digits;
	return before;
}
int ios::rdstate() const { return state_; }
void ios::clear(int state)
{
	lock();
	state_ = state;
	unlock();
}
ios::operator void *() const { return state_ & (badbit | failbit) ? nullptr : const_cast<ios *>(this); }
int ios::operator!() const { return state_ & (badbit | failbit); }
int ios::good() const { return state_ == goodbit; }
int ios::eof() const { return state_ & eofbit; }
int ios::fail() const { return state_ & (badbit | failbit); }
int ios::bad() const { return state_ & badbit; }
streambuf *ios::rdbuf() const { return buffer_; }
int ios::delbuf() const { return owned_; }
void ios::delbuf(int owned) { owned_ = owned; }
long &ios::iword(int index) const { return x_statebuf[index]; }
void *&ios::pword(int index) const { return reinterpret_cast<void *&>(x_statebuf[index]); }

long ios::bitalloc()
{
	lockc();
	const long flag = x_maxbit <<= 1;
	unlockc();
	return flag;
}

int ios::xalloc()
{
	lockc();
	const int index = x_curindex >= OWN_NUMBERS - 1 ? EOF : ++x_curindex;
	unlockc();
	return index;
}

void ios::setlock()
{
	--unlocked_;
	if (buffer_)
		buffer_->setlock();
}
void ios::clrlock()
{
	if (unlocked_ <= 0)
		++unlocked_;
	if (buffer_)
		buffer_->clrlock();
}
void ios::lock()
{
	if (unlocked_ < 0)
		EnterCriticalSection(&section_);
}
void ios::unlock()
{
	if (unlocked_ < 0)
		LeaveCriticalSection(&section_);
}
void ios::lockbuf()
{
	if (buffer_)
		buffer_->lock();
}
void ios::unlockbuf()
{
	if (buffer_)
		buffer_->unlock();
}
void ios::lockc() { EnterCriticalSection(&x_lockc); }
void ios::unlockc() { LeaveCriticalSection(&x_lockc); }
_CRT_CRITICAL_SECTION *ios::lockptr() { return &section_; }

ios &__cdecl dec(ios &stream)
{
	stream.setf(ios::dec, ios::basefield);
	return stream;
}
ios &__cdecl hex(ios &stream)
{
	stream.setf(ios::hex, ios::basefield);
	return stream;
}
ios &__cdecl oct(ios &stream)
{
	stream.setf(ios::oct, ios::basefield);
	return stream;
}

/* Streams on a buffer of the caller's. */
iostream::iostream() {}
iostream::iostream(streambuf *buffer) : ios(buffer), istream(buffer), ostream(buffer) {}
iostream::iostream(const iostream &other) : ios(other), istream(other), ostream(other) {}
iostream::~iostream() {}
iostream &iostream::operator=(streambuf *buffer)
{
	istream::operator=(buffer);
	ostream::operator=(buffer);
	return *this;
}
iostream &iostream::operator=(iostream &other) { return *this = other.rdbuf(); }

istream_withassign::istream_withassign() {}
istream_withassign::istream_withassign(streambuf *buffer) : ios(buffer), istream(buffer) {}
istream_withassign::istream_withassign(const istream_withassign &other) : ios(other), istream(other) {}
istream_withassign::~istream_withassign() {}
istream &istream_withassign::operator=(const istream &other) { return istream::operator=(other); }
istream &istream_withassign::operator=(streambuf *buffer) { return istream::operator=(buffer); }
istream_withassign &istream_withassign::operator=(const istream_withassign &other)
{
	istream::operator=(other);
	return *this;
}

ostream_withassign::ostream_withassign() {}
ostream_withassign::ostream_withassign(streambuf *buffer) : ios(buffer), ostream(buffer) {}
ostream_withassign::ostream_withassign(const ostream_withassign &other) : ios(other), ostream(other) {}
ostream_withassign::~ostream_withassign() {}
ostream &ostream_withassign::operator=(const ostream &other) { return ostream::operator=(other); }
ostream &ostream_withassign::operator=(streambuf *buffer) { return ostream::operator=(buffer); }
ostream_withassign &ostream_withassign::operator=(const ostream_withassign &other)
{
	ostream::operator=(other);
	return *this;
}

/* Streams on files. */
#define FILE_STREAM(NAME, BASE, ASSIGNED, WAY) \
	NAME::NAME() : ios(new filebuf), BASE(ios::rdbuf()) { delbuf(1); } \
	NAME::NAME(const char *name, int mode, int sharing) : NAME() \
	{ \
		if (!rdbuf()->open(name, mode | (WAY), sharing)) \
			state_ |= failbit; \
	} \
	NAME::NAME(int file) : ios(new filebuf(file)), BASE(ios::rdbuf()) { delbuf(1); } \
	NAME::NAME(int file, char *buffer, int length) : ios(new filebuf(file, buffer, length)), BASE(ios::rdbuf()) { delbuf(1); } \
	NAME::NAME(const NAME &other) : ios(other), BASE(other) {} \
	NAME &NAME::operator=(ASSIGNED other) \
	{ \
		BASE::operator=(other); \
		return *this; \
	} \
	NAME::~NAME() {} \
	streambuf *NAME::setbuf(char *buffer, int length) \
	{ \
		if (is_open()) { \
			clear(state_ | failbit); \
			return nullptr; \
		} \
		return rdbuf()->setbuf(buffer, length); \
	} \
	filebuf *NAME::rdbuf() const { return static_cast<filebuf *>(ios::rdbuf()); } \
	void NAME::attach(int file) \
	{ \
		if (!rdbuf()->attach(file)) \
			clear(state_ | failbit); \
	} \
	int NAME::fd() const { return rdbuf()->fd(); } \
	int NAME::is_open() const { return rdbuf()->is_open(); } \
	void NAME::open(const char *name, int mode, int sharing) \
	{ \
		if (is_open() || !rdbuf()->open(name, mode | (WAY), sharing)) \
			clear(state_ | failbit); \
	} \
	void NAME::close() { clear(rdbuf()->close() ? 0 : state_ | failbit); } \
	int NAME::setmode(int mode) { return rdbuf()->setmode(mode); }
FILE_STREAM(ifstream, istream, const ifstream &, in)
FILE_STREAM(ofstream, ostream, const ofstream &, out)
FILE_STREAM(fstream, iostream, fstream &, 0)

/* Streams on memory; one that adds to a text starts at its end, and counts what was there. */
static strstreambuf *on_memory(char *buffer, int length, int mode)
{
	strstreambuf *const made = new strstreambuf(buffer, length, buffer);
	if (mode & (ios::app | ios::ate))
		made->seekoff(streamoff(strlen(buffer)), ios::beg, ios::out);
	return made;
}

istrstream::istrstream(char *text) : istrstream(text, 0) {}
istrstream::istrstream(char *buffer, int length) : ios(new strstreambuf(buffer, length)), istream(ios::rdbuf()) { delbuf(1); }
istrstream::istrstream(const istrstream &other) : ios(other), istream(other) {}
istrstream &istrstream::operator=(const istrstream &other)
{
	istream::operator=(other);
	return *this;
}
istrstream::~istrstream() {}
strstreambuf *istrstream::rdbuf() const { return static_cast<strstreambuf *>(ios::rdbuf()); }
char *istrstream::str() { return rdbuf()->str(); }

ostrstream::ostrstream() : ios(new strstreambuf), ostream(ios::rdbuf()) { delbuf(1); }
ostrstream::ostrstream(char *buffer, int length, int mode)
	: ios(on_memory(buffer, length, mode)), ostream(ios::rdbuf())
{
	delbuf(1);
}
ostrstream::ostrstream(const ostrstream &other) : ios(other), ostream(other) {}
ostrstream &ostrstream::operator=(const ostrstream &other)
{
	ostream::operator=(other);
	return *this;
}
ostrstream::~ostrstream() {}
int ostrstream::pcount() const { return rdbuf()->out_waiting(); }
strstreambuf *ostrstream::rdbuf() const { return static_cast<strstreambuf *>(ios::rdbuf()); }
char *ostrstream::str() { return rdbuf()->str(); }

strstream::strstream() : ios(new strstreambuf), iostream(ios::rdbuf()) { delbuf(1); }
strstream::strstream(char *buffer, int length, int mode)
	: ios(on_memory(buffer, length, mode)), iostream(ios::rdbuf())
{
	delbuf(1);
}
strstream::strstream(const strstream &other) : ios(other), iostream(other) {}
strstream &strstream::operator=(strstream &other)
{
	iostream::operator=(other);
	return *this;
}
strstream::~strstream() {}
int strstream::pcount() const { return rdbuf()->out_waiting(); }
strstreambuf *strstream::rdbuf() const { return static_cast<strstreambuf *>(ios::rdbuf()); }
char *strstream::str() { return rdbuf()->str(); }

stdiostream::stdiostream(FILE *stream) : ios(new stdiobuf(stream)), iostream(ios::rdbuf()) { delbuf(1); }
stdiostream::stdiostream(const stdiostream &other) : ios(other), iostream(other) {}
stdiostream &stdiostream::operator=(stdiostream &other)
{
	iostream::operator=(other);
	return *this;
}
stdiostream::~stdiostream() {}
stdiobuf *stdiostream::rdbuf() const { return static_cast<stdiobuf *>(ios::rdbuf()); }

/* The standard streams. They are made in memory of their own when the library starts, and never destroyed: a program's last objects may
 * still write to them. */
extern "C" void raven_start_streams();
extern "C" void raven_end_streams();
inline void *operator new(size_t, void *place) { return place; }

/* The objects are there from the first moment; their constructors run here and not among the starters, so that the order is known. */
struct raven_place_in {
	alignas(istream_withassign) char bytes[sizeof(istream_withassign)];
};
struct raven_place_out {
	alignas(ostream_withassign) char bytes[sizeof(ostream_withassign)];
};
EXPORT raven_place_in raven_cin __asm__("?cin@@3Vistream_withassign@@A");
EXPORT raven_place_out raven_cout __asm__("?cout@@3Vostream_withassign@@A"), raven_cerr __asm__("?cerr@@3Vostream_withassign@@A"),
	raven_clog __asm__("?clog@@3Vostream_withassign@@A");

class raven_streams : public ios {
public:
	static void start()
	{
		InitializeCriticalSection(&x_lockc);
		streambuf *files[4];
		for (int index = 0; index < 4; ++index)
			files[index] = new (standard_files[index]) filebuf(index < 3 ? index : 2);
		new (&raven_cin) istream_withassign(files[0]);
		new (&raven_cout) ostream_withassign(files[1]);
		new (&raven_cerr) ostream_withassign(files[2]);
		new (&raven_clog) ostream_withassign(files[3]);
		tie_all();
		cerr.setf(unitbuf);
		cin.delbuf(1);
		cout.delbuf(1);
		cerr.delbuf(1);
		clog.delbuf(1);
	}
	/* The three standard files of the C library take over, each byte as it comes. */
	static void join_files()
	{
		if (sunk_with_stdio)
			return;
		sunk_with_stdio = 1;
		FILE *const files = __iob_func();
		const size_t stride = sizeof(void *) == 8 ? 48 : 32;
		const auto file = [&](int index) { return reinterpret_cast<FILE *>(reinterpret_cast<char *>(files) + index * stride); };
		cin = new stdiobuf(file(0));
		cin.delbuf(1);
		stdiobuf *const output = new stdiobuf(file(1)), *const errors = new stdiobuf(file(2));
		cout = output;
		cout.delbuf(1);
		cout.setf(unitbuf | stdio);
		output->setrwbuf(0, 80);
		cerr = errors;
		cerr.delbuf(1);
		cerr.setf(unitbuf | stdio);
		errors->setrwbuf(0, 80);
		tie_all();
	}

private:
	static void tie_all()
	{
		cin.tie(&cout);
		cerr.tie(&cout);
		clog.tie(&cout);
	}
};

extern "C" void raven_start_streams() { raven_streams::start(); }
extern "C" void raven_end_streams()
{
	cout.flush();
	clog.flush();
}

void ios::sync_with_stdio() { raven_streams::join_files(); }

/* Each file of a program that includes the header has one of these. */
Iostream_init::Iostream_init() {}
Iostream_init::Iostream_init(ios &stream, int kind)
{
	stream.delbuf(1);
	if (kind >= 0)
		stream.tie(&cout);
	if (kind > 0)
		stream.setf(ios::unitbuf);
}
Iostream_init::~Iostream_init()
{
	cout.flush();
	cerr.flush();
	clog.flush();
}
Iostream_init &Iostream_init::operator=(const Iostream_init &) { return *this; }
