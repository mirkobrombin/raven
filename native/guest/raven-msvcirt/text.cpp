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

istream &istream::read(char *to, int size)
{
	if (ipfx(1)) {
		count_ = rdbuf()->sgetn(to, size);
		if (count_ < size)
			state_ |= eofbit | failbit;
		isfx();
	}
	return *this;
}
istream &istream::read(unsigned char *to, int size) { return read(reinterpret_cast<char *>(to), size); }
istream &istream::read(signed char *to, int size) { return read(reinterpret_cast<char *>(to), size); }

int istream::peek()
{
	if (!ipfx(1))
		return EOF;
	const int letter = rdbuf()->sgetc();
	isfx();
	return letter;
}

istream &istream::putback(char letter)
{
	if (good()) {
		lockbuf();
		if (rdbuf()->sputbackc(letter) == EOF)
			clear(state_ | failbit);
		unlockbuf();
	}
	return *this;
}

int istream::sync()
{
	lockbuf();
	const int answer = rdbuf()->sync();
	unlockbuf();
	if (answer == EOF)
		clear(state_ | badbit | failbit);
	return answer;
}

istream &istream::seekg(streampos place)
{
	lockbuf();
	if (rdbuf()->seekpos(place, in) == EOF)
		clear(state_ | failbit);
	unlockbuf();
	return *this;
}
istream &istream::seekg(streamoff by, ios::seek_dir from)
{
	lockbuf();
	if (rdbuf()->seekoff(by, from, in) == EOF)
		clear(state_ | failbit);
	unlockbuf();
	return *this;
}
streampos istream::tellg()
{
	lockbuf();
	const streampos place = rdbuf()->seekoff(0, cur, in);
	unlockbuf();
	if (place == EOF)
		clear(state_ | failbit);
	return place;
}

istream &istream::operator>>(istream &(__cdecl *change)(istream &))
{
	change(*this);
	return *this;
}
istream &istream::operator>>(ios &(__cdecl *change)(ios &))
{
	change(*this);
	return *this;
}

istream &istream::operator>>(char &to)
{
	if (ipfx(0)) {
		const int letter = rdbuf()->sbumpc();
		if (letter == EOF)
			state_ |= eofbit | badbit;
		else
			to = char(letter);
		isfx();
	}
	return *this;
}
istream &istream::operator>>(unsigned char &to) { return *this >> reinterpret_cast<char &>(to); }
istream &istream::operator>>(signed char &to) { return *this >> reinterpret_cast<char &>(to); }

/* A word, as long as the width leaves room for with its end. */
istream &istream::operator>>(char *to)
{
	if (ipfx(0)) {
		int count = 0;
		if (!to)
			state_ |= failbit;
		else {
			for (int letter; !width_ || count < width_ - 1; ++count) {
				letter = rdbuf()->sgetc();
				if (letter == EOF)
					state_ |= eofbit;
				if (letter == EOF || isspace(letter))
					break;
				to[count] = char(letter);
				rdbuf()->stossc();
			}
			if (count)
				to[count] = '\0';
			else
				state_ |= failbit;
		}
		width_ = 0;
		isfx();
	}
	return *this;
}
istream &istream::operator>>(unsigned char *to) { return *this >> reinterpret_cast<char *>(to); }
istream &istream::operator>>(signed char *to) { return *this >> reinterpret_cast<char *>(to); }

istream &istream::operator>>(streambuf *to)
{
	if (ipfx(0)) {
		bool some = false;
		for (int letter; (letter = rdbuf()->sbumpc()) != EOF; some = true)
			if (to->sputc(letter) == EOF)
				break;
		if (!some)
			state_ |= failbit;
		isfx();
	}
	return *this;
}

/* The letters of a whole number, and what it counts by: zero when the number itself says. */
int istream::getint(char *text)
{
	int base = flags_ & dec ? 10 : flags_ & hex ? 16 : flags_ & oct ? 8 : 0;
	int count = 0, digits = 0;
	int letter = rdbuf()->sgetc();
	if (letter == '+' || letter == '-') {
		text[count++] = char(letter);
		letter = rdbuf()->snextc();
	}
	if (letter == '0' && (!base || base == 16)) {
		text[count++] = '0';
		++digits;
		letter = rdbuf()->snextc();
		if (letter == 'x' || letter == 'X') {
			text[count++] = char(letter);
			letter = rdbuf()->snextc();
			base = 16;
			digits = 0;
		} else if (!base)
			base = 8;
	}
	const int limit = base == 8 ? '8' : '9' + 1;
	while (count < NUMBER_SIZE - 1 && ((letter >= '0' && letter < limit) || (base == 16 && ((letter | 32) >= 'a' && (letter | 32) <= 'f')))) {
		text[count++] = char(letter);
		++digits;
		letter = rdbuf()->snextc();
	}
	if (digits) {
		if (letter == EOF)
			state_ |= eofbit;
	} else {
		/* What only looked like a number goes back. */
		state_ |= count || letter != EOF ? failbit : failbit | eofbit;
		while (count)
			if (rdbuf()->sputbackc(text[--count]) == EOF)
				state_ |= badbit;
	}
	text[count] = '\0';
	return base;
}

istream &istream::operator>>(long &to)
{
	char text[NUMBER_SIZE];
	if (ipfx(0)) {
		const int base = getint(text);
		*_errno() = 0;
		char *end;
		to = strtol(text, &end, base);
		if (*_errno() == RANGE_ERROR)
			state_ |= failbit;
		isfx();
	}
	return *this;
}
istream &istream::operator>>(unsigned long &to)
{
	char text[NUMBER_SIZE];
	if (ipfx(0)) {
		const int base = getint(text);
		*_errno() = 0;
		char *end;
		to = strtoul(text, &end, base);
		/* One with a minus before it comes out as another number. */
		if (to == ~0ul && *_errno() == RANGE_ERROR)
			state_ |= failbit;
		isfx();
	}
	return *this;
}
/* Unlike a long, one that is too large only becomes the largest there is. */
istream &istream::operator>>(int &to)
{
	char text[NUMBER_SIZE];
	if (ipfx(0)) {
		const int base = getint(text);
		char *end;
		to = strtol(text, &end, base);
		isfx();
	}
	return *this;
}
istream &istream::operator>>(unsigned int &to) { return *this >> reinterpret_cast<unsigned long &>(to); }

istream &istream::operator>>(short &to)
{
	char text[NUMBER_SIZE];
	if (ipfx(0)) {
		const int base = getint(text);
		char *end;
		const long value = strtol(text, &end, base);
		if (value > 32767 || value < -32768) {
			state_ |= failbit;
			to = value > 0 ? 32767 : -32768;
		} else
			to = short(value);
		isfx();
	}
	return *this;
}
istream &istream::operator>>(unsigned short &to)
{
	char text[NUMBER_SIZE];
	if (ipfx(0)) {
		const int base = getint(text);
		*_errno() = 0;
		char *end;
		const unsigned long value = strtoul(text, &end, base);
		if ((value > 65535 && value < static_cast<unsigned long>(-32768)) || (value == ~0ul && *_errno() == RANGE_ERROR)) {
			state_ |= failbit;
			to = 65535;
		} else
			to = static_cast<unsigned short>(value);
		isfx();
	}
	return *this;
}

/* The letters of a number with a fraction, at most `size` of them; how many there were. */
int istream::getdouble(char *text, int size)
{
	int count = 0, digits = 0;
	bool dot = false, power = false;
	int letter = rdbuf()->sgetc();
	for (; count < size; letter = rdbuf()->snextc()) {
		if (letter >= '0' && letter <= '9')
			digits += !power;
		else if (letter == '+' || letter == '-') {
			if (count && (text[count - 1] | 32) != 'e')
				break;
		} else if (letter == '.') {
			if (dot || power)
				break;
			dot = true;
		} else if ((letter | 32) == 'e' && letter != EOF) {
			if (power)
				break;
			power = true;
		} else
			break;
		text[count++] = char(letter);
	}
	if (letter == EOF)
		state_ |= eofbit;
	if (!digits || count == size)
		state_ |= failbit;
	text[count] = '\0';
	return count;
}

istream &istream::operator>>(double &to)
{
	char text[DOUBLE_SIZE + 1];
	if (ipfx(0)) {
		if (getdouble(text, DOUBLE_SIZE))
			to = atof(text);
		isfx();
	}
	return *this;
}
istream &istream::operator>>(long double &to)
{
	char text[LONG_DOUBLE_SIZE + 1];
	if (ipfx(0)) {
		if (getdouble(text, LONG_DOUBLE_SIZE))
			to = atof(text);
		isfx();
	}
	return *this;
}
istream &istream::operator>>(float &to)
{
	char text[FLOAT_SIZE + 1];
	if (ipfx(0)) {
		if (getdouble(text, FLOAT_SIZE)) {
			const double value = atof(text), most = 3.4028234663852886e+38;
			to = float(value > most ? most : value < -most ? -most : value);
		}
		isfx();
	}
	return *this;
}

/* Writing. */
ostream::ostream() : spare_(0) {}
ostream::ostream(streambuf *buffer) : ios(buffer), spare_(0) { init(buffer); }
ostream::ostream(const ostream &other) : ios(other), spare_(0) { init(other.rdbuf()); }
ostream::~ostream() {}
ostream &ostream::operator=(streambuf *buffer)
{
	assign_default();
	init(buffer);
	return *this;
}
ostream &ostream::operator=(const ostream &other) { return *this = other.rdbuf(); }

int ostream::opfx()
{
	lock();
	if (state_ != goodbit) {
		state_ |= failbit;
		unlock();
		return 0;
	}
	lockbuf();
	if (tied_ && tied_ != this)
		tied_->flush();
	return 1;
}

void ostream::osfx()
{
	unlockbuf();
	width_ = 0;
	if (flags_ & unitbuf)
		flush();
	if (flags_ & stdio) {
		char *const files = reinterpret_cast<char *>(__iob_func());
		const size_t stride = sizeof(void *) == 8 ? 48 : 32;
		fflush(reinterpret_cast<FILE *>(files + stride));
		fflush(reinterpret_cast<FILE *>(files + 2 * stride));
	}
	unlock();
}

ostream &ostream::flush()
{
	lock();
	lockbuf();
	if (rdbuf() && rdbuf()->sync() == EOF)
		state_ |= failbit;
	unlockbuf();
	unlock();
	return *this;
}

ostream &__cdecl flush(ostream &stream) { return stream.flush(); }
ostream &__cdecl endl(ostream &stream) { return (stream << '\n').flush(); }
ostream &__cdecl ends(ostream &stream) { return stream << '\0'; }

ostream &ostream::operator<<(ostream &(__cdecl *change)(ostream &))
{
	change(*this);
	return *this;
}
ostream &ostream::operator<<(ios &(__cdecl *change)(ios &))
{
	change(*this);
	return *this;
}

/* A text of two parts, filled up to the width where the flags say. */
ostream &ostream::writepad(const char *lead, const char *text)
{
	const int leading = int(strlen(lead)), length = int(strlen(text));
	int room = width_ - leading - length;
	const auto fill = [&] {
		for (; room > 0; --room)
			if (rdbuf()->sputc(static_cast<unsigned char>(fill_)) == EOF)
				state_ |= failbit | badbit;
	};
	if (!(flags_ & (left | internal)))
		fill();
	if (rdbuf()->sputn(lead, leading) != leading)
		state_ |= failbit | badbit;
	if (flags_ & internal)
		fill();
	if (rdbuf()->sputn(text, length) != length)
		state_ |= failbit | badbit;
	fill();
	return *this;
}

ostream &ostream::operator<<(const char *text)
{
	if (opfx()) {
		writepad("", text);
		osfx();
	}
	return *this;
}
ostream &ostream::operator<<(const unsigned char *text) { return *this << reinterpret_cast<const char *>(text); }
ostream &ostream::operator<<(const signed char *text) { return *this << reinterpret_cast<const char *>(text); }

ostream &ostream::operator<<(char letter)
{
	if (opfx()) {
		/* A zero has no length in a text that is filled up, and is only written without a width. */
		if (width_) {
			const char text[2] = { letter, '\0' };
			writepad("", text);
		} else if (rdbuf()->sputc(static_cast<unsigned char>(letter)) == EOF)
			state_ |= failbit | badbit;
		osfx();
	}
	return *this;
}
ostream &ostream::operator<<(unsigned char letter) { return *this << char(letter); }
ostream &ostream::operator<<(signed char letter) { return *this << char(letter); }

/* What stands before a whole number, and how the C library writes it. */
static const char *whole_form(long flags, long value, bool has_sign, char lead[3])
{
	int at = 0;
	const char *form = has_sign ? "%ld" : "%lu";
	if (flags & ios::hex) {
		form = flags & ios::uppercase ? "%lX" : "%lx";
		if (value && flags & ios::showbase) {
			lead[at++] = '0';
			lead[at++] = flags & ios::uppercase ? 'X' : 'x';
		}
	} else if (flags & ios::oct) {
		form = "%lo";
		if (value && flags & ios::showbase)
			lead[at++] = '0';
	} else if (value && (!has_sign || value > 0) && flags & ios::showpos)
		lead[at++] = '+';
	lead[at] = '\0';
	return form;
}

ostream &ostream::operator<<(long value)
{
	char lead[3], text[NUMBER_SIZE];
	if (opfx()) {
		const char *const form = whole_form(flags_, value, true, lead);
		_snprintf(text, sizeof text, form, value);
		writepad(lead, text);
		osfx();
	}
	return *this;
}
ostream &ostream::operator<<(unsigned long value)
{
	char lead[3], text[NUMBER_SIZE];
	if (opfx()) {
		const char *const form = whole_form(flags_, long(value), false, lead);
		_snprintf(text, sizeof text, form, value);
		writepad(lead, text);
		osfx();
	}
	return *this;
}
ostream &ostream::operator<<(int value) { return *this << long(value); }
ostream &ostream::operator<<(unsigned int value) { return *this << static_cast<unsigned long>(value); }
ostream &ostream::operator<<(short value)
{
	return flags_ & (hex | oct) ? *this << static_cast<unsigned long>(static_cast<unsigned short>(value)) : *this << long(value);
}
ostream &ostream::operator<<(unsigned short value) { return *this << static_cast<unsigned long>(value); }

ostream &ostream::operator<<(const void *place)
{
	char text[20];
	if (opfx()) {
		_snprintf(text, sizeof text, "%p", place);
		writepad(flags_ & uppercase ? "0X" : "0x", text);
		osfx();
	}
	return *this;
}

/* A number with a fraction, with no more digits than its type holds; all of them when nobody chose. */
void ostream::raven_fraction(double value, int most)
{
	char form[16], text[400], *to = form;
	if (opfx()) {
		*to++ = '%';
		if (flags_ & showpos)
			*to++ = '+';
		if (flags_ & showpoint)
			*to++ = '#';
		*to++ = '.';
		*to++ = '*';
		const int kind = flags_ & floatfield;
		const char letter = kind == fixed ? 'f' : kind == scientific ? 'e' : 'g';
		*to++ = letter != 'f' && flags_ & uppercase ? char(letter - 32) : letter;
		*to = '\0';
		_snprintf(text, sizeof text, form, precision_ < 0 || precision_ > most ? most : precision_, value);
		const bool sign = *text == '-' || *text == '+';
		const char lead[2] = { sign ? *text : '\0', '\0' };
		writepad(lead, text + sign);
		osfx();
	}
}
ostream &ostream::operator<<(double value)
{
	raven_fraction(value, 15);
	return *this;
}
ostream &ostream::operator<<(long double value) { return *this << double(value); }
ostream &ostream::operator<<(float value)
{
	raven_fraction(value, 6);
	return *this;
}

ostream &ostream::operator<<(streambuf *from)
{
	if (opfx()) {
		for (int letter; (letter = from->sbumpc()) != EOF;)
			if (rdbuf()->sputc(letter) == EOF) {
				state_ |= failbit;
				break;
			}
		osfx();
	}
	return *this;
}

ostream &ostream::put(char letter)
{
	if (opfx()) {
		if (rdbuf()->sputc(static_cast<unsigned char>(letter)) == EOF)
			state_ |= failbit | badbit;
		osfx();
	}
	return *this;
}
ostream &ostream::put(unsigned char letter) { return put(char(letter)); }
ostream &ostream::put(signed char letter) { return put(char(letter)); }

ostream &ostream::write(const char *text, int size)
{
	if (opfx()) {
		if (rdbuf()->sputn(text, size) != size)
			state_ |= failbit | badbit;
		osfx();
	}
	return *this;
}
ostream &ostream::write(const unsigned char *text, int size) { return write(reinterpret_cast<const char *>(text), size); }
ostream &ostream::write(const signed char *text, int size) { return write(reinterpret_cast<const char *>(text), size); }

ostream &ostream::seekp(streampos place)
{
	lockbuf();
	if (rdbuf()->seekpos(place, out) == EOF)
		clear(state_ | failbit);
	unlockbuf();
	return *this;
}
ostream &ostream::seekp(streamoff by, ios::seek_dir from)
{
	lockbuf();
	if (rdbuf()->seekoff(by, from, out) == EOF)
		clear(state_ | failbit);
	unlockbuf();
	return *this;
}
streampos ostream::tellp()
{
	lockbuf();
	const streampos place = rdbuf()->seekoff(0, cur, out);
	unlockbuf();
	if (place == EOF)
		clear(state_ | failbit);
	return place;
}
