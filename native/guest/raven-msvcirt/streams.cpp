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
