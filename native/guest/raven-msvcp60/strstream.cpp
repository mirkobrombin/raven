/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Texts in an array of the program, or in memory that grows and that the program may take over. */
#include "streams.h"

#pragma vtordisp(push, 0)

namespace std {

void strstreambuf::_Init(int room, char *text, char *end, int mode)
{
	enum { LEAST = 32 };
	base::_Init();
	saved_ = high_ = nullptr;
	least_ = LEAST;
	mode_ = mode;
	allocate_ = nullptr;
	release_ = nullptr;
	if (!text) {
		if (room > least_)
			least_ = room;
		mode_ |= DYNAMIC;
		return;
	}
	const size_t size = room < 0 ? 0x7fffffff : !room ? strlen(text) : room;
	high_ = text + size;
	if (!end) {
		setg(text, text, high_);
		return;
	}
	if (end < text)
		end = text;
	if (end > high_)
		end = high_;
	setp(end, high_);
	setg(text, text, end);
}

void strstreambuf::_Tidy()
{
	if ((mode_ & (ALLOCATED | FROZEN)) == ALLOCATED) {
		if (release_)
			release_(eback());
		else
			operator delete(eback());
	}
	high_ = nullptr;
	mode_ &= ~(ALLOCATED | FROZEN);
}

strstreambuf::~strstreambuf() { _Tidy(); }

/* A frozen text belongs to the program, and nothing more is written to it. */
void strstreambuf::freeze(bool frozen)
{
	if (frozen && !(mode_ & FROZEN)) {
		mode_ |= FROZEN;
		saved_ = epptr();
		setp(pbase(), pptr(), eback());
	} else if (!frozen && mode_ & FROZEN) {
		mode_ &= ~FROZEN;
		setp(pbase(), pptr(), saved_);
	}
}

int strstreambuf::overflow(int letter)
{
	if (letter == -1)
		return 0;
	if (pptr() && pptr() < epptr())
		return static_cast<unsigned char>(*_Pninc() = char(letter));
	if (!(mode_ & DYNAMIC) || mode_ & (CONSTANT | FROZEN))
		return -1;
	char *const old = eback();
	const int before = pptr() ? int(epptr() - old) : 0, more = before / 2 < least_ ? least_ : before / 2, written = pptr() ? int(pptr() - old) : 0,
		started = pbase() ? int(pbase() - old) : 0, read = gptr() ? int(gptr() - old) : 0;
	char *const made = static_cast<char *>(allocate_ ? allocate_(before + more) : operator new(before + more));
	if (!made)
		return -1;
	if (before) {
		memcpy(made, old, before);
		if (mode_ & ALLOCATED) {
			if (release_)
				release_(old);
			else
				operator delete(old);
		}
	}
	mode_ |= ALLOCATED;
	setp(made + started, made + written, made + before + more);
	setg(made, made + read, made + written + 1);
	high_ = made + written;
	return static_cast<unsigned char>(*_Pninc() = char(letter));
}
