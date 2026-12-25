/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The buffers under the old streams: the plain one, and those over files, over memory and over the C library's files. */
#include "streams.h"

enum { ORDINARY_SIZE = 512, TEXT = 0x4000, BINARY = 0x8000, NO_LIMIT = 0x7fffffff };

const int filebuf::openprot = 0644, filebuf::sh_none = 0x800, filebuf::sh_read = 0xa00, filebuf::sh_write = 0xc00, filebuf::binary = BINARY,
	filebuf::text = TEXT;

static int byte(char letter) { return static_cast<unsigned char>(letter); }

streambuf::streambuf()
	: owned_(0), unbuffered_(0), kept_(EOF), base_(nullptr), base_end_(nullptr), put_first_(nullptr), put_(nullptr), put_end_(nullptr), get_first_(nullptr),
	  get_(nullptr), get_end_(nullptr), unlocked_(-1)
{
	InitializeCriticalSection(&section_);
}

streambuf::streambuf(char *buffer, int length) : streambuf()
{
	setbuf(buffer, length);
}

/* A copy looks at the same memory, which stays the first one's to give back. */
streambuf::streambuf(const streambuf &other) : streambuf() { *this = other; }

streambuf &streambuf::operator=(const streambuf &other)
{
	if (this == &other)
		return *this;
	setb(other.base_, other.base_end_, 0);
	unbuffered_ = other.unbuffered_;
	kept_ = other.kept_;
	put_first_ = other.put_first_;
	put_ = other.put_;
	put_end_ = other.put_end_;
	setg(other.get_first_, other.get_, other.get_end_);
	unlocked_ = other.unlocked_;
	return *this;
}

streambuf::~streambuf()
{
	DeleteCriticalSection(&section_);
	if (owned_)
		delete base_;
}

char *streambuf::base() const { return base_; }
char *streambuf::ebuf() const { return base_end_; }
char *streambuf::pbase() const { return put_first_; }
char *streambuf::pptr() const { return put_; }
char *streambuf::epptr() const { return put_end_; }
char *streambuf::eback() const { return get_first_; }
char *streambuf::gptr() const { return get_; }
char *streambuf::egptr() const { return get_end_; }
int streambuf::blen() const { return int(base_end_ - base_); }
int streambuf::in_avail() const { return get_ < get_end_ ? int(get_end_ - get_) : 0; }
int streambuf::out_waiting() const { return put_ > put_first_ ? int(put_ - put_first_) : 0; }
int streambuf::unbuffered() const { return unbuffered_; }
void streambuf::unbuffered(int none) { unbuffered_ = none; }
void streambuf::pbump(int by) { put_ += by; }
void streambuf::gbump(int by) { get_ += by; }

void streambuf::setp(char *first, char *end)
{
	put_first_ = put_ = first;
	put_end_ = end;
}

void streambuf::setg(char *first, char *at, char *end)
{
	get_first_ = first;
	get_ = at;
	get_end_ = end;
}

void streambuf::setb(char *first, char *end, int owned)
{
	if (owned_)
		delete base_;
	owned_ = owned;
	base_ = first;
	base_end_ = end;
}

int streambuf::allocate() { return base_ || unbuffered_ ? 0 : doallocate(); }

int streambuf::doallocate()
{
	char *const memory = new char[ORDINARY_SIZE];
	if (!memory)
		return EOF;
	setb(memory, memory + ORDINARY_SIZE, 1);
	return 1;
}

streambuf *streambuf::setbuf(char *buffer, int length)
{
	if (base_)
		return nullptr;
	if (buffer && length > 0) {
		unbuffered_ = 0;
		setb(buffer, buffer + length, 0);
	} else
		unbuffered_ = 1;
	return this;
}

int streambuf::sync() { return get_ < get_end_ || put_ > put_first_ ? EOF : 0; }
streampos streambuf::seekoff(streamoff, ios::seek_dir, int) { return EOF; }
streampos streambuf::seekpos(streampos place, int which) { return seekoff(place, ios::beg, which); }

/* Without a buffer the next byte waits in kept_ once somebody has looked at it. */
int streambuf::sgetc()
{
	if (unbuffered_) {
		if (kept_ == EOF)
			kept_ = underflow();
		return kept_;
	}
	return underflow();
}

int streambuf::sbumpc()
{
	if (unbuffered_) {
		const int letter = kept_ == EOF ? underflow() : kept_;
		kept_ = EOF;
		return letter;
	}
	const int letter = get_ < get_end_ ? byte(*get_) : underflow();
	++get_;
	return letter;
}

int streambuf::snextc()
{
	if (unbuffered_) {
		if (kept_ == EOF)
			underflow();
		return kept_ = underflow();
	}
	if (get_ >= get_end_ && underflow() == EOF)
		return EOF;
	++get_;
	return get_ < get_end_ ? byte(*get_) : underflow();
}

void streambuf::stossc()
{
	if (unbuffered_) {
		if (kept_ == EOF)
			underflow();
		kept_ = EOF;
	} else {
		if (get_ >= get_end_)
			underflow();
		if (get_ < get_end_)
			++get_;
	}
}

int streambuf::sputbackc(char letter)
{
	if (get_ > get_first_) {
		*--get_ = letter;
		return byte(letter);
	}
	return pbackfail(byte(letter));
}

int streambuf::pbackfail(int letter)
{
	if (get_ > get_first_) {
		*--get_ = char(letter);
		return letter;
	}
	if (seekoff(-1, ios::cur, ios::in) == EOF)
		return EOF;
	if (!unbuffered_ && get_end_ > get_) {
		memmove(get_ + 1, get_, get_end_ - get_ - 1);
		*get_ = char(letter);
	}
	return letter;
}

int streambuf::sputc(int letter)
{
	if (put_ < put_end_) {
		*put_++ = char(letter);
		return byte(char(letter));
	}
	return overflow(byte(char(letter)));
}

int streambuf::sputn(const char *text, int count) { return xsputn(text, count); }
int streambuf::sgetn(char *to, int count) { return xsgetn(to, count); }

int streambuf::xsputn(const char *text, int count)
{
	int done = 0;
	while (done < count) {
		if (put_ < put_end_) {
			const int room = int(put_end_ - put_), part = room < count - done ? room : count - done;
			memcpy(put_, text + done, part);
			put_ += part;
			done += part;
		} else if (overflow(byte(text[done])) == EOF)
			break;
		else
			++done;
	}
	return done;
}

int streambuf::xsgetn(char *to, int count)
{
	int done = 0;
	if (unbuffered_) {
		if (kept_ == EOF)
			kept_ = underflow();
		for (; done < count && kept_ != EOF; kept_ = underflow())
			to[done++] = char(kept_);
		return done;
	}
	while (done < count && underflow() != EOF) {
		const int left = int(get_end_ - get_), part = left < count - done ? left : count - done;
		if (part <= 0)
			continue;
		memcpy(to + done, get_, part);
		get_ += part;
		done += part;
	}
	return done;
}

void streambuf::setlock() { --unlocked_; }
void streambuf::clrlock()
{
	if (unlocked_ <= 0)
		++unlocked_;
}
void streambuf::lock()
{
	if (unlocked_ < 0)
		EnterCriticalSection(&section_);
}
void streambuf::unlock()
{
	if (unlocked_ < 0)
		LeaveCriticalSection(&section_);
}
_CRT_CRITICAL_SECTION *streambuf::lockptr() { return &section_; }

/* What a buffer looks like inside, for its author, on the standard output. */
void streambuf::dbp()
{
	char text[400];
	const int length = _snprintf(text, sizeof text,
		"\nSTREAMBUF DEBUG INFO: this=%p, %sbuffered\nbase()=%p, ebuf()=%p,  blen()=%d\npbase()=%p, pptr()=%p, epptr()=%p\neback()=%p, gptr()=%p, egptr()=%p\n",
		static_cast<void *>(this), unbuffered_ ? "un" : "", base_, base_end_, blen(), put_first_, put_, put_end_, get_first_, get_, get_end_);
	_write(1, text, length < 0 ? sizeof text : length);
}

/* Files. */
filebuf::filebuf() : file_(raven_closed), raven_opened_(0) {}
filebuf::filebuf(int file) : file_(file), raven_opened_(0) {}
filebuf::filebuf(int file, char *buffer, int length) : file_(file), raven_opened_(0) { filebuf::setbuf(buffer, length); }
filebuf::filebuf(const filebuf &other) : streambuf(other), file_(other.file_), raven_opened_(0) {}

filebuf &filebuf::operator=(const filebuf &other)
{
	streambuf::operator=(other);
	file_ = other.file_;
	raven_opened_ = 0;
	return *this;
}

/* Only a file opened here is closed here; one that came as a number stays open, with what was written to it in it. */
filebuf::~filebuf()
{
	lock();
	if (raven_opened_)
		close();
	else
		filebuf::sync();
	unlock();
}

int filebuf::fd() const { return file_; }
int filebuf::is_open() const { return file_ != raven_closed; }

filebuf *filebuf::attach(int file)
{
	if (file_ != raven_closed)
		return nullptr;
	lock();
	file_ = file;
	allocate();
	unlock();
	return this;
}

filebuf *filebuf::open(const char *name, int mode, int sharing)
{
	enum { READ, WRITE, READ_WRITE, APPEND = 8, CREATE = 0x100, EMPTY = 0x200, ONLY_NEW = 0x400, ALL_MAY = 0x180 };
	enum { DENY_BOTH = 0x10, DENY_NONE = 0x40 };
	if (file_ != raven_closed)
		return nullptr;
	int how = mode & ios::binary ? BINARY : TEXT;
	if (mode & (ios::app | ios::trunc))
		mode |= ios::out;
	switch (mode & (ios::in | ios::out)) {
	case ios::in: how |= READ; break;
	case ios::out: how |= WRITE; break;
	case ios::in | ios::out: how |= READ_WRITE; break;
	default: return nullptr;
	}
	if (mode & ios::app)
		how |= APPEND;
	if (mode & ios::trunc || (mode & ios::out && !(mode & (ios::in | ios::app | ios::ate | ios::noreplace))))
		how |= EMPTY;
	if (!(mode & ios::nocreate))
		how |= mode & ios::noreplace ? CREATE | ONLY_NEW : CREATE;
	const int others = sharing & sh_none ? DENY_NONE - ((3 - (sharing >> 9 & 3)) << 4) : DENY_NONE;
	const int opened = _sopen(name, how, others, sharing & ALL_MAY);
	if (opened == raven_closed)
		return nullptr;
	lock();
	file_ = opened;
	raven_opened_ = 1;
	allocate();
	if (mode & ios::ate && seekoff(0, ios::end, mode & (ios::in | ios::out)) == EOF) {
		_close(file_);
		file_ = raven_closed;
		raven_opened_ = 0;
	}
	unlock();
	return is_open() ? this : nullptr;
}

filebuf *filebuf::close()
{
	if (file_ == raven_closed)
		return nullptr;
	lock();
	const int written = sync(), closed = _close(file_);
	if (closed != raven_closed)
		file_ = raven_closed;
	unlock();
	return written == EOF || closed == raven_closed ? nullptr : this;
}

int filebuf::setmode(int mode)
{
	if (mode != TEXT && mode != BINARY)
		return EOF;
	lock();
	const int before = sync() == EOF ? EOF : _setmode(file_, mode);
	unlock();
	return before;
}

streambuf *filebuf::setbuf(char *buffer, int length)
{
	if (file_ != raven_closed && base_)
		return nullptr;
	lock();
	if (buffer && length > 0) {
		unbuffered_ = 0;
		setb(buffer, buffer + length, 0);
	} else
		unbuffered_ = 1;
	unlock();
	return this;
}

streampos filebuf::seekoff(streamoff by, ios::seek_dir from, int)
{
	lock();
	const streampos place = sync() == EOF ? EOF : _lseek(file_, by, from);
	unlock();
	return place;
}

/* What was written goes to the file, and what was read ahead goes back to it: a line's end counts for two bytes in a file of text. */
int filebuf::sync()
{
	if (file_ == raven_closed)
		return EOF;
	if (put_ > put_first_) {
		const int waiting = int(put_ - put_first_);
		if (_write(file_, put_first_, waiting) != waiting)
			return EOF;
	}
	setp(nullptr, nullptr);
	if (get_ < get_end_) {
		long back = long(get_end_ - get_);
		const int mode = _setmode(file_, TEXT);
		if (mode != raven_closed && mode != TEXT)
			_setmode(file_, mode);
		if (mode & TEXT)
			for (const char *at = get_; at < get_end_; ++at)
				back += *at == '\n';
		if (_lseek(file_, -back, ios::cur) == -1)
			return EOF;
	}
	setg(nullptr, nullptr, nullptr);
	return 0;
}

int filebuf::overflow(int letter)
{
	if (allocate() == EOF || sync() == EOF)
		return EOF;
	if (unbuffered_) {
		const char one = char(letter);
		return letter == EOF || _write(file_, &one, 1) == 1 ? 1 : EOF;
	}
	setp(base_, base_end_);
	if (letter != EOF)
		sputc(letter);
	return 1;
}

int filebuf::underflow()
{
	if (get_ < get_end_)
		return byte(*get_);
	if (allocate() == EOF || sync() == EOF)
		return EOF;
	if (unbuffered_) {
		char one;
		return _read(file_, &one, 1) > 0 ? byte(one) : EOF;
	}
	const int count = _read(file_, base_, blen());
	if (count <= 0)
		return EOF;
	setg(base_, base_, base_ + count);
	return byte(*get_);
}

/* Memory. */
strstreambuf::strstreambuf() : growing_(1), growth_(1), spare_(0), constant_(0), allocate_(nullptr), release_(nullptr) {}
strstreambuf::strstreambuf(int growth) : strstreambuf() { growth_ = growth; }
strstreambuf::strstreambuf(char *buffer, int length, char *put) { _init(buffer, length, put); }
strstreambuf::strstreambuf(unsigned char *buffer, int length, unsigned char *put)
{
	_init(reinterpret_cast<char *>(buffer), length, reinterpret_cast<char *>(put));
}
strstreambuf::strstreambuf(void *(__cdecl *allocate)(long), void(__cdecl *release)(void *)) : strstreambuf()
{
	allocate_ = allocate;
	release_ = release;
}
strstreambuf::strstreambuf(const strstreambuf &other) : streambuf(other) { *this = other; }

strstreambuf &strstreambuf::operator=(const strstreambuf &other)
{
	streambuf::operator=(other);
	growing_ = 0;
	growth_ = other.growth_;
	spare_ = other.spare_;
	constant_ = 1;
	allocate_ = other.allocate_;
	release_ = other.release_;
	return *this;
}

/* A length of zero is that of the text in the buffer; one below zero is no limit. */
void strstreambuf::_init(char *buffer, int length, char *put)
{
	growing_ = growth_ = spare_ = 0;
	constant_ = 1;
	allocate_ = nullptr;
	release_ = nullptr;
	char *const end = length > 0 ? buffer + length : !length ? buffer + strlen(buffer) : reinterpret_cast<char *>(
		reinterpret_cast<size_t>(buffer) > ~size_t(0) - NO_LIMIT ? ~size_t(0) : reinterpret_cast<size_t>(buffer) + NO_LIMIT);
	setb(buffer, end, 0);
	if (put) {
		setg(buffer, buffer, put);
		setp(put, end);
	} else
		setg(buffer, buffer, end);
}

strstreambuf::~strstreambuf()
{
	if (!growing_ || !base_)
		return;
	if (release_)
		release_(base_);
	else
		delete base_;
	base_ = nullptr;
}

void strstreambuf::freeze(int frozen)
{
	if (!constant_)
		growing_ = !frozen;
}

char *strstreambuf::str()
{
	freeze();
	return base_;
}

int strstreambuf::sync() { return 0; }

streambuf *strstreambuf::setbuf(char *, int length)
{
	if (length)
		growth_ = length;
	return this;
}

int strstreambuf::doallocate()
{
	const int had = blen(), wanted = had + (growth_ > 0 ? growth_ : 1), size = wanted;
	char *const memory = static_cast<char *>(allocate_ ? allocate_(size) : ::operator new(size));
	if (!memory)
		return EOF;
	char *const old = base_;
	if (old) {
		memcpy(memory, old, had);
		const ptrdiff_t moved = memory - old;
		if (get_end_) {
			get_first_ += moved;
			get_ += moved;
			get_end_ += moved;
		}
		if (put_end_) {
			put_first_ += moved;
			put_ += moved;
			put_end_ += moved;
		}
	}
	if (release_)
		release_(old);
	else
		delete old;
	owned_ = 0;
	base_ = memory;
	base_end_ = memory + size;
	return 1;
}

int strstreambuf::overflow(int letter)
{
	if (put_ >= put_end_) {
		if (!growing_ || doallocate() == EOF)
			return EOF;
		if (put_end_)
			put_end_ = base_end_;
		else
			setp(get_end_ ? get_end_ : base_, base_end_);
	}
	if (letter != EOF)
		*put_++ = char(letter);
	return 1;
}

/* What was written can be read as soon as it is there. */
int strstreambuf::underflow()
{
	if (get_ >= get_end_ && put_ > get_end_)
		setg(get_first_ ? get_first_ : base_, get_ ? get_ : base_, put_);
	return get_ < get_end_ ? byte(*get_) : EOF;
}

streampos strstreambuf::seekoff(streamoff by, ios::seek_dir from, int which)
{
	if (from < ios::beg || from > ios::end || !(which & (ios::in | ios::out)))
		return EOF;
	char *put = put_, *get = get_;
	if (which & ios::in) {
		underflow();
		get = (from == ios::beg ? get_first_ : from == ios::cur ? get_ : get_end_) + by;
		if (get < get_first_ || get > get_end_)
			return EOF;
	}
	if (which & ios::out) {
		if (!put_end_ && (!growing_ || overflow(EOF) == EOF))
			return EOF;
		put = (from == ios::beg ? put_first_ : from == ios::cur ? put_ : put_end_) + by;
		if (put < put_first_)
			return EOF;
		if (put > put_end_) {
			const ptrdiff_t place = put - put_first_, missing = put - base_end_;
			const int growth = growth_;
			if (!growing_)
				return EOF;
			if (missing > 0) {
				if (growth_ < missing)
					growth_ = int(by > missing ? by : missing);
				const int made = doallocate();
				growth_ = growth;
				if (made == EOF)
					return EOF;
				put = put_first_ + place;
			}
		}
	}
	if (which & ios::in)
		get_ += get - get_;
	if (which & ios::out)
		put_ = put;
	return streampos(which & ios::out ? put_ - put_first_ : get_ - get_first_);
}

/* Files of the C library. */
stdiobuf::stdiobuf(FILE *stream) : stream_(stream) { unbuffered_ = 1; }
stdiobuf::stdiobuf(const stdiobuf &other) : streambuf(other), stream_(other.stream_) {}
stdiobuf &stdiobuf::operator=(const stdiobuf &other)
{
	streambuf::operator=(other);
	stream_ = other.stream_;
	return *this;
}
stdiobuf::~stdiobuf() { stdiobuf::sync(); }
FILE *stdiobuf::stdiofile() { return stream_; }

/* The buffer's first part holds what is read and its second what is written. */
int stdiobuf::setrwbuf(int reading, int writing)
{
	if (sync() == EOF)
		return 0;
	setp(nullptr, nullptr);
	setg(nullptr, nullptr, nullptr);
	const int size = (reading > 0 ? reading : 0) + (writing > 0 ? writing : 0);
	char *const memory = size ? new char[size] : nullptr;
	if (!memory) {
		unbuffered_ = 1;
		return 0;
	}
	setb(memory, memory + size, 1);
	unbuffered_ = 0;
	if (reading > 0)
		setg(memory, memory + reading, memory + reading);
	if (writing > 0)
		setp(memory + size - writing, memory + size);
	return 1;
}

int stdiobuf::overflow(int letter)
{
	for (const char *at = put_first_; at < put_; ++at)
		if (fputc(byte(*at), stream_) == EOF)
			return EOF;
	put_ = put_first_;
	if (letter == EOF)
		return 1;
	if (!unbuffered_ && put_ < put_end_) {
		*put_++ = char(letter);
		return 1;
	}
	return fputc(byte(char(letter)), stream_);
}

int stdiobuf::underflow()
{
	if (unbuffered_ || !get_end_)
		return fgetc(stream_);
	if (get_ >= get_end_) {
		const int room = int(get_end_ - get_first_);
		int count = 0;
		for (int letter; count < room && (letter = fgetc(stream_)) != EOF;)
			get_first_[count++] = char(letter);
		get_ = get_end_ - count;
		memmove(get_, get_first_, count);
	}
	return get_ < get_end_ ? byte(*get_) : EOF;
}

int stdiobuf::pbackfail(int letter)
{
	if (get_ > get_first_) {
		*--get_ = char(letter);
		return letter;
	}
	return ungetc(letter, stream_);
}

int stdiobuf::sync()
{
	if (overflow(EOF) == EOF)
		return EOF;
	if (get_ < get_end_) {
		long back = long(get_end_ - get_);
		for (const char *at = get_; at < get_end_; ++at)
			back += *at == '\n';
		if (fseek(stream_, -back, ios::cur))
			return EOF;
		get_ = get_end_;
	}
	return 0;
}

streampos stdiobuf::seekoff(streamoff by, ios::seek_dir from, int)
{
	if (sync() == EOF || fseek(stream_, by, from))
		return EOF;
	return ftell(stream_);
}
