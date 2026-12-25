/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What all streams share, the files they work on, and the standard ones. */
#include "streams.h"

template <class E>
static FILE *standard(int index)
{
	/* The size of a stream of the C library. */
	enum { SIZE = sizeof(void *) == 8 ? 48 : 32 };
	return reinterpret_cast<FILE *>(reinterpret_cast<char *>(__iob_func()) + index * SIZE);
}

int raven_read(FILE *file, char &letter)
{
	const int read = fgetc(file);
	letter = char(read);
	return read != -1;
}
int raven_read(FILE *file, wchar_t &letter) { return (letter = fgetwc(file)) != 0xffff; }
bool raven_write(FILE *file, char letter) { return fputc(static_cast<unsigned char>(letter), file) != -1; }
bool raven_write(FILE *file, wchar_t letter) { return fputwc(letter, file) != 0xffff; }
bool raven_unread(FILE *file, char letter) { return ungetc(static_cast<unsigned char>(letter), file) != -1; }
bool raven_unread(FILE *file, wchar_t letter) { return ungetwc(letter, file) != 0xffff; }

namespace std {

FILE *__cdecl __Fiopen(const char *name, int mode)
{
	enum { IN = ios_base::in, OUT = ios_base::out, TRUNC = ios_base::trunc, APP = ios_base::app, BINARY = ios_base::binary };
	static const struct {
		int mode;
		const char *text;
	} modes[] = { { IN, "r" }, { OUT, "w" }, { OUT | TRUNC, "w" }, { OUT | APP, "a" }, { IN | BINARY, "rb" }, { OUT | BINARY, "wb" },
		{ OUT | TRUNC | BINARY, "wb" }, { OUT | APP | BINARY, "ab" }, { IN | OUT, "r+" }, { IN | OUT | TRUNC, "w+" }, { IN | OUT | APP, "a+" },
		{ IN | OUT | BINARY, "r+b" }, { IN | OUT | TRUNC | BINARY, "w+b" }, { IN | OUT | APP | BINARY, "a+b" } };
	for (const auto &one : modes) {
		if (one.mode != (mode & ~ios_base::ate))
			continue;
		FILE *const file = fopen(name, one.text);
		if (file && mode & ios_base::ate && fseek(file, 0, ios_base::end)) {
			fclose(file);
			return nullptr;
		}
		return file;
	}
	return nullptr;
}

int ios_base::_Index = 0;
bool ios_base::_Sync = true;

ios_base &ios_base::operator=(const ios_base &other)
{
	if (this != &other) {
		if (!stdstr_)
			words_ = nullptr, listeners_ = nullptr;
		state_ = other.state_;
		except_ = goodbit;
		copyfmt(other);
	}
	return *this;
}

ios_base::~ios_base() { _Tidy(); }

void ios_base::_Init()
{
	except_ = goodbit;
	format_ = skipws | dec;
	precision_ = 6;
	width_ = 0;
	words_ = nullptr;
	listeners_ = nullptr;
	state_ = goodbit;
}

void ios_base::_Addstd() { stdstr_ = 1; }

void ios_base::clear(int state, bool again)
{
	state_ = state & _Statmask;
	const int refused = state_ & except_;
	if (!refused)
		return;
	if (again)
		throw;
	throw failure(string(refused & badbit ? "ios::badbit set" : refused & failbit ? "ios::failbit set" : "ios::eofbit set"));
}
