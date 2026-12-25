/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Reading from and writing to the old streams: bytes, texts and numbers. */
#include "streams.h"

enum { NUMBER_SIZE = 16, FLOAT_SIZE = 20, DOUBLE_SIZE = 28, LONG_DOUBLE_SIZE = 32, RANGE_ERROR = 34 };

/* Reading. */
istream::istream() : delimiter_(0), count_(0) { flags_ |= skipws; }
istream::istream(streambuf *buffer) : ios(buffer), delimiter_(0), count_(0)
{
	init(buffer);
	flags_ |= skipws;
}
istream::istream(const istream &other) : ios(other), delimiter_(0), count_(0)
{
	init(other.rdbuf());
	flags_ |= skipws;
}
istream::~istream() {}

istream &istream::operator=(streambuf *buffer)
{
	assign_default();
	init(buffer);
	count_ = 0;
	flags_ |= skipws;
	return *this;
}
istream &istream::operator=(const istream &other) { return *this = other.rdbuf(); }

int istream::gcount() const { return count_; }

/* What comes before each reading; a need of zero is that of a formatted one, which may skip blanks. */
int istream::ipfx(int need)
{
	lock();
	if (need)
		count_ = 0;
	if (state_ != goodbit) {
		state_ |= failbit;
		unlock();
		return 0;
	}
	lockbuf();
	if (tied_ && (!need || need > rdbuf()->in_avail()))
		tied_->flush();
	if (!need && flags_ & skipws) {
		eatwhite();
		if (state_ != goodbit) {
			state_ |= failbit;
			unlockbuf();
			unlock();
			return 0;
		}
	}
	return 1;
}

void istream::isfx()
{
	unlockbuf();
	unlock();
}

void istream::eatwhite()
{
	lockbuf();
	int letter = rdbuf()->sgetc();
	while (letter != EOF && isspace(letter))
		letter = rdbuf()->snextc();
	if (letter == EOF)
		state_ |= eofbit;
	unlockbuf();
}

istream &__cdecl ws(istream &stream)
{
	stream.eatwhite();
	return stream;
}

int istream::get()
{
	if (!ipfx(1))
		return EOF;
	const int letter = rdbuf()->sbumpc();
	if (letter == EOF)
		state_ |= eofbit;
	else
		count_ = 1;
	isfx();
	return letter;
}

istream &istream::get(char &to)
{
	const int letter = get();
	if (letter == EOF)
		state_ |= failbit;
	to = char(letter);
	return *this;
}
istream &istream::get(unsigned char &to) { return get(reinterpret_cast<char &>(to)); }
istream &istream::get(signed char &to) { return get(reinterpret_cast<char &>(to)); }

/* A line up to its end, which stays unless getline asked for it; a buffer that fills up before is no failure. */
istream &istream::get(char *to, int size, int end)
{
	if (ipfx(1)) {
		int letter = 0;
		while (count_ < size - 1) {
			letter = rdbuf()->sgetc();
			if (letter == EOF) {
				state_ |= count_ ? eofbit : eofbit | failbit;
				break;
			}
			if (letter == end) {
				if (delimiter_) {
					++count_;
					rdbuf()->stossc();
				}
				break;
			}
			if (to)
				*to++ = char(letter);
			++count_;
			rdbuf()->stossc();
		}
		delimiter_ = 0;
		isfx();
	}
	if (to && size > 0)
		*to = '\0';
	return *this;
}
istream &istream::get(char *to, int size, char end) { return get(to, size, int(static_cast<unsigned char>(end))); }
istream &istream::get(unsigned char *to, int size, char end) { return get(reinterpret_cast<char *>(to), size, end); }
istream &istream::get(signed char *to, int size, char end) { return get(reinterpret_cast<char *>(to), size, end); }

istream &istream::getline(char *to, int size, char end)
{
	lock();
	delimiter_ = 1;
	get(to, size, int(static_cast<unsigned char>(end)));
	delimiter_ = 0;
	unlock();
	return *this;
}
istream &istream::getline(unsigned char *to, int size, char end) { return getline(reinterpret_cast<char *>(to), size, end); }
istream &istream::getline(signed char *to, int size, char end) { return getline(reinterpret_cast<char *>(to), size, end); }

istream &istream::get(streambuf &to, char end)
{
	if (ipfx(1)) {
		for (int letter; (letter = rdbuf()->sgetc()) != static_cast<unsigned char>(end);) {
			if (letter == EOF) {
				state_ |= eofbit;
				break;
			}
			if (to.sputc(letter) == EOF)
				break;
			++count_;
			rdbuf()->stossc();
		}
		isfx();
	}
	return *this;
}

istream &istream::ignore(int most, int end)
{
	if (ipfx(1)) {
		while (count_ < most) {
			const int letter = rdbuf()->sbumpc();
			if (letter == EOF) {
				state_ |= eofbit | failbit;
				break;
			}
			++count_;
			if (letter == end)
				break;
		}
		isfx();
	}
	return *this;
}
