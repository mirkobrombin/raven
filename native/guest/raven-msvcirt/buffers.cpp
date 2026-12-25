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
