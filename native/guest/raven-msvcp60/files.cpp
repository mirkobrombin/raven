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

locale ios_base::imbue(const locale &next)
{
	const locale before = locale_;
	locale_ = next;
	_Callfns(imbue_event);
	return before;
}

int __cdecl ios_base::xalloc()
{
	_Lockit lock;
	return _Index++;
}

void ios_base::register_callback(event_callback told, int index)
{
	raven_listener *const made = new raven_listener;
	made->next = listeners_;
	made->index = index;
	made->told = told;
	listeners_ = made;
}

void ios_base::_Callfns(event what)
{
	for (raven_listener *one = listeners_; one; one = one->next)
		one->told(what, *this, one->index);
}

ios_base::_Iosarray &ios_base::_Findarr(int index)
{
	_Iosarray *unused = nullptr;
	for (_Iosarray *one = words_; one; one = one->next)
		if (one->index == index)
			return *one;
		else if (!unused && !one->number && !one->pointer)
			unused = one;
	if (!unused) {
		unused = new _Iosarray;
		unused->next = words_;
		words_ = unused;
	}
	unused->index = index;
	unused->number = 0;
	unused->pointer = nullptr;
	return *unused;
}

void ios_base::_Tidy()
{
	_Callfns(erase_event);
	while (words_) {
		_Iosarray *const next = words_->next;
		delete words_;
		words_ = next;
	}
	while (listeners_) {
		raven_listener *const next = listeners_->next;
		delete listeners_;
		listeners_ = next;
	}
}

ios_base &ios_base::copyfmt(const ios_base &other)
{
	if (this != &other) {
		_Tidy();
		for (const _Iosarray *one = other.words_; one; one = one->next)
			if (one->number || one->pointer) {
				_Iosarray &copy = _Findarr(one->index);
				copy.number = one->number;
				copy.pointer = one->pointer;
			}
		locale_ = other.locale_;
		format_ = other.format_;
		precision_ = other.precision_;
		width_ = other.width_;
		_Callfns(copyfmt_event);
	}
	exceptions(other.except_);
	return *this;
}

/* Every character goes to the C library at once, so the two are always in step. */
bool __cdecl ios_base::sync_with_stdio(bool with)
{
	const bool before = _Sync;
	_Sync = with;
	return before;
}
