/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The streams of the C++ library of Visual C++ 6: reading, writing, files, and texts in memory. */
#pragma once
#include "money.h"

/* The objects of that compiler have no word before a virtual base for calls out of a constructor. */
#pragma vtordisp(push, 0)

int raven_read(FILE *file, char &letter);
int raven_read(FILE *file, wchar_t &letter);
bool raven_write(FILE *file, char letter);
bool raven_write(FILE *file, wchar_t letter);
bool raven_unread(FILE *file, char letter);
bool raven_unread(FILE *file, wchar_t letter);

namespace std {

EXPORT FILE *__cdecl __Fiopen(const char *name, int mode);

template <class E, class T = char_traits<E>>
class EXPORT basic_ostream : virtual public basic_ios<E, T> {
public:
	typedef basic_ostream<E, T> own;
	typedef basic_ios<E, T> ios;
	typedef ostreambuf_iterator<E, T> place;
	typedef num_put<E, place> writer;

	explicit basic_ostream(basic_streambuf<E, T> *with, bool standard = false, bool start = true)
	{
		if (start)
			ios::init(with, standard);
	}
	basic_ostream(_Uninitialized) { ios_base::_Addstd(); }
	basic_ostream(const own &other) = default;
	own &operator=(const own &other) = default;
	virtual ~basic_ostream() {}
	bool opfx()
	{
		if (ios::good() && ios::tie())
			ios::tie()->flush();
		return ios::good();
	}
	void osfx()
	{
		if (ios::flags() & ios_base::unitbuf)
			flush();
	}
	own &operator<<(own &(__cdecl *change)(own &)) { return change(*this); }
	own &operator<<(ios &(__cdecl *change)(ios &))
	{
		change(*this);
		return *this;
	}
	own &operator<<(ios_base &(__cdecl *change)(ios_base &))
	{
		change(*this);
		return *this;
	}
	own &operator<<(bool value) { return number(value); }
	own &operator<<(short value)
	{
		const int base = ios::flags() & ios_base::basefield;
		return number(base == ios_base::oct || base == ios_base::hex ? long(static_cast<unsigned short>(value)) : long(value));
	}
	own &operator<<(unsigned short value) { return number(static_cast<unsigned long>(value)); }
	own &operator<<(int value) { return number(long(value)); }
	own &operator<<(unsigned int value) { return number(static_cast<unsigned long>(value)); }
	own &operator<<(long value) { return number(value); }
	own &operator<<(unsigned long value) { return number(value); }
#ifdef _WIN64
	own &operator<<(__int64 value) { return number(value); }
	own &operator<<(unsigned __int64 value) { return number(value); }
#endif
	own &operator<<(float value) { return number(double(value)); }
	own &operator<<(double value) { return number(value); }
	own &operator<<(long double value) { return number(value); }
	own &operator<<(const void *value) { return number(value); }
	own &operator<<(basic_streambuf<E, T> *from)
	{
		int state = ios_base::goodbit;
		bool copied = false;
		if (opfx() && from)
			try {
				for (typename T::int_type letter = T::eof();; copied = true) {
					letter = copied ? from->snextc() : from->sgetc();
					if (T::eq_int_type(T::eof(), letter))
						break;
					if (T::eq_int_type(T::eof(), ios::rdbuf()->sputc(T::to_char_type(letter)))) {
						state |= ios_base::badbit;
						break;
					}
				}
			} catch (...) {
				ios::setstate(ios_base::badbit, true);
			}
		ios::width(0);
		ios::setstate(!from ? int(ios_base::badbit) : copied ? state : state | ios_base::failbit);
		osfx();
		return *this;
	}
	own &put(E letter) { return write(&letter, 1); }
	own &write(const E *text, streamsize count)
	{
		int state = ios_base::goodbit;
		if (!opfx())
			state |= ios_base::badbit;
		else
			try {
				if (ios::rdbuf()->sputn(text, count) != count)
					state |= ios_base::badbit;
			} catch (...) {
				ios::setstate(ios_base::badbit, true);
			}
		ios::setstate(state);
		osfx();
		return *this;
	}
	own &flush()
	{
		if (!ios::fail() && ios::rdbuf()->pubsync() == -1)
			ios::setstate(ios_base::badbit);
		return *this;
	}
	own &seekp(streampos to)
	{
		if (!ios::fail())
			ios::rdbuf()->pubseekpos(to, ios_base::out);
		return *this;
	}
	own &seekp(streamoff to, ios_base::seekdir way)
	{
		if (!ios::fail())
			ios::rdbuf()->pubseekoff(to, way, ios_base::out);
		return *this;
	}
	streampos tellp() { return ios::fail() ? streampos(-1) : ios::rdbuf()->pubseekoff(0, ios_base::cur, ios_base::out); }

private:
	template <class N>
	own &number(N value)
	{
		int state = ios_base::goodbit;
		if (opfx())
			try {
				if (use_facet<writer>(ios::getloc()).put(place(ios::rdbuf()), *this, ios::fill(), value).failed())
					state |= ios_base::badbit;
			} catch (...) {
				ios::setstate(ios_base::badbit, true);
			}
		ios::setstate(state);
		osfx();
		return *this;
	}
};

/* Writes a text filled up to the width. */
template <class E, class T, class C>
basic_ostream<E, T> &raven_put(basic_ostream<E, T> &to, const C *text, size_t count, E (*letter)(basic_ostream<E, T> &, C))
{
	int state = ios_base::goodbit;
	size_t room = to.width() <= 0 || size_t(to.width()) <= count ? 0 : to.width() - count;
	if (!to.opfx())
		state |= ios_base::badbit;
	else
		try {
			bool good = true;
			const bool left = (to.flags() & ios_base::adjustfield) == ios_base::left;
			for (; !left && good && room; --room)
				good = !T::eq_int_type(T::eof(), to.rdbuf()->sputc(to.fill()));
			if (sizeof(C) == sizeof(E))
				good = good && to.rdbuf()->sputn(reinterpret_cast<const E *>(text), count) == streamsize(count);
			else
				for (size_t at = 0; good && at < count; ++at)
					good = !T::eq_int_type(T::eof(), to.rdbuf()->sputc(letter(to, text[at])));
			for (; good && room; --room)
				good = !T::eq_int_type(T::eof(), to.rdbuf()->sputc(to.fill()));
			to.width(0);
			if (!good)
				state |= ios_base::badbit;
		} catch (...) {
			to.setstate(ios_base::badbit, true);
		}
	to.setstate(state);
	to.osfx();
	return to;
}

template <class E, class T = char_traits<E>>
class EXPORT basic_istream : virtual public basic_ios<E, T> {
public:
	typedef basic_istream<E, T> own;
	typedef basic_ios<E, T> ios;
	typedef typename T::int_type I;
	typedef istreambuf_iterator<E, T> place;
	typedef num_get<E, place> reader;

	explicit basic_istream(basic_streambuf<E, T> *with, bool standard = false) : count_(0) { ios::init(with, standard); }
	basic_istream(_Uninitialized) { ios_base::_Addstd(); }
	basic_istream(const own &other) = default;
	own &operator=(const own &other) = default;
	virtual ~basic_istream() {}
	bool ipfx(bool keep_spaces = false)
	{
		if (ios::good()) {
			if (ios::tie())
				ios::tie()->flush();
			if (!keep_spaces && ios::flags() & ios_base::skipws)
				spaces(ios_base::failbit | ios_base::eofbit);
			if (ios::good())
				return true;
		}
		ios::setstate(ios_base::failbit);
		return false;
	}
	void isfx() {}
	own &operator>>(own &(__cdecl *change)(own &)) { return change(*this); }
	own &operator>>(ios &(__cdecl *change)(ios &))
	{
		change(*this);
		return *this;
	}
	own &operator>>(ios_base &(__cdecl *change)(ios_base &))
	{
		change(*this);
		return *this;
	}
	own &operator>>(bool &value) { return number(value); }
	own &operator>>(short &value) { return small(value, -32768, 32767); }
	own &operator>>(unsigned short &value) { return number(value); }
	own &operator>>(int &value) { return small(value, long(0x80000000), 0x7fffffff); }
	own &operator>>(unsigned int &value) { return number(value); }
	own &operator>>(long &value) { return number(value); }
	own &operator>>(unsigned long &value) { return number(value); }
#ifdef _WIN64
	own &operator>>(__int64 &value) { return number(value); }
	own &operator>>(unsigned __int64 &value) { return number(value); }
#endif
	own &operator>>(float &value) { return number(value); }
	own &operator>>(double &value) { return number(value); }
	own &operator>>(long double &value) { return number(value); }
	own &operator>>(void *&value) { return number(value); }
	own &operator>>(basic_streambuf<E, T> *to)
	{
		int state = ios_base::goodbit;
		bool copied = false;
		if (ipfx() && to)
			copied = drain(*to, false, E(0), state, nullptr);
		ios::setstate(copied ? state : state | ios_base::failbit);
		return *this;
	}
	I get()
	{
		I letter = T::eof();
		int state = ios_base::goodbit;
		count_ = 0;
		if (ipfx(true))
			try {
				letter = ios::rdbuf()->sbumpc();
				if (T::eq_int_type(T::eof(), letter))
					state |= ios_base::eofbit | ios_base::failbit;
				else
					++count_;
			} catch (...) {
				ios::setstate(ios_base::badbit, true);
			}
		ios::setstate(state);
		return letter;
	}
	own &get(E *to, streamsize room) { return get(to, room, ios::widen('\n')); }
	own &get(E *to, streamsize room, E end) { return line(to, room, end, false); }
	own &get(E &letter)
	{
		const I read = get();
		if (!T::eq_int_type(T::eof(), read))
			letter = T::to_char_type(read);
		return *this;
	}
	own &get(basic_streambuf<E, T> &to) { return get(to, ios::widen('\n')); }
	own &get(basic_streambuf<E, T> &to, E end)
	{
		int state = ios_base::goodbit;
		count_ = 0;
		if (ipfx(true))
			drain(to, true, end, state, &count_);
		ios::setstate(count_ ? state : state | ios_base::failbit);
		return *this;
	}
	own &getline(E *to, streamsize room) { return getline(to, room, ios::widen('\n')); }
	own &getline(E *to, streamsize room, E end) { return line(to, room, end, true); }
	own &ignore(streamsize most = 1, I end = T::eof())
	{
		int state = ios_base::goodbit;
		count_ = 0;
		if (ipfx(true) && most > 0)
			try {
				while (most == 0x7fffffff || --most >= 0) {
					const I letter = ios::rdbuf()->sbumpc();
					if (T::eq_int_type(T::eof(), letter)) {
						state |= ios_base::eofbit;
						break;
					}
					++count_;
					if (T::eq_int_type(letter, end))
						break;
				}
			} catch (...) {
				ios::setstate(ios_base::badbit, true);
			}
		ios::setstate(state);
		return *this;
	}
	own &read(E *to, streamsize count)
	{
		int state = ios_base::goodbit;
		count_ = 0;
		if (ipfx(true))
			try {
				count_ = ios::rdbuf()->sgetn(to, count);
				if (count_ != count)
					state |= ios_base::eofbit | ios_base::failbit;
			} catch (...) {
				ios::setstate(ios_base::badbit, true);
			}
		ios::setstate(state);
		return *this;
	}
	streamsize readsome(E *to, streamsize count)
	{
		count_ = 0;
		const streamsize ready = ios::rdbuf() ? ios::rdbuf()->in_avail() : -1;
		if (ready < 0)
			ios::setstate(ios_base::eofbit);
		else if (ready > 0)
			read(to, ready < count ? ready : count);
		return gcount();
	}
	I peek()
	{
		count_ = 0;
		return ipfx(true) ? ios::rdbuf()->sgetc() : T::eof();
	}
	own &putback(E letter)
	{
		if (ios::good() && T::eq_int_type(T::eof(), ios::rdbuf()->sputbackc(letter)))
			ios::setstate(ios_base::badbit);
		return *this;
	}
	own &unget()
	{
		if (ios::good() && T::eq_int_type(T::eof(), ios::rdbuf()->sungetc()))
			ios::setstate(ios_base::badbit);
		return *this;
	}
	streamsize gcount() const { return count_; }
	int sync()
	{
		if (!ios::rdbuf())
			return -1;
		if (ios::rdbuf()->pubsync() != -1)
			return 0;
		ios::setstate(ios_base::badbit);
		return -1;
	}
	own &seekg(streampos to)
	{
		if (!ios::fail())
			ios::rdbuf()->pubseekpos(to, ios_base::in);
		return *this;
	}
	own &seekg(streamoff to, ios_base::seekdir way)
	{
		if (!ios::fail())
			ios::rdbuf()->pubseekoff(to, way, ios_base::in);
		return *this;
	}
	streampos tellg() { return ios::fail() ? streampos(-1) : ios::rdbuf()->pubseekoff(0, ios_base::cur, ios_base::in); }

private:
	template <class, class>
	friend struct raven_reading;

	/* Passes over spaces, and marks the stream with a state when nothing follows them. */
	void spaces(int at_end)
	{
		int state = ios_base::goodbit;
		try {
			const ctype<E> &letters = use_facet<ctype<E>>(ios::getloc());
			for (I letter = ios::rdbuf()->sgetc();; letter = ios::rdbuf()->snextc())
				if (T::eq_int_type(T::eof(), letter)) {
					state |= at_end;
					break;
				} else if (!letters.is(ctype_base::space, T::to_char_type(letter)))
					break;
		} catch (...) {
			ios::setstate(ios_base::badbit, true);
		}
		ios::setstate(state);
	}
	bool drain(basic_streambuf<E, T> &to, bool stops, E end, int &state, streamsize *count)
	{
		bool copied = false;
		try {
			for (I letter = ios::rdbuf()->sgetc();; letter = ios::rdbuf()->snextc()) {
				if (T::eq_int_type(T::eof(), letter)) {
					state |= ios_base::eofbit;
					break;
				}
				if (stops && T::eq(T::to_char_type(letter), end))
					break;
				if (T::eq_int_type(T::eof(), to.sputc(T::to_char_type(letter))))
					break;
				copied = true;
				if (count)
					++*count;
			}
		} catch (...) {
			ios::setstate(ios_base::badbit, true);
		}
		return copied;
	}
	own &line(E *to, streamsize room, E end, bool takes_end)
	{
		int state = ios_base::goodbit;
		count_ = 0;
		if (ipfx(true) && room > 0)
			try {
				for (I letter = ios::rdbuf()->sgetc();; letter = ios::rdbuf()->snextc()) {
					if (T::eq_int_type(T::eof(), letter)) {
						state |= ios_base::eofbit;
						break;
					}
					if (T::eq(T::to_char_type(letter), end)) {
						if (takes_end) {
							++count_;
							ios::rdbuf()->sbumpc();
						}
						break;
					}
					if (--room <= 0) {
						if (takes_end)
							state |= ios_base::failbit;
						break;
					}
					*to++ = T::to_char_type(letter);
					++count_;
				}
			} catch (...) {
				ios::setstate(ios_base::badbit, true);
			}
		*to = E(0);
		ios::setstate(count_ ? state : state | ios_base::failbit);
		return *this;
	}
	template <class N>
	own &number(N &value)
	{
		int state = ios_base::goodbit;
		if (ipfx())
			try {
				use_facet<reader>(ios::getloc()).get(place(ios::rdbuf()), place(nullptr), *this, state, value);
			} catch (...) {
				ios::setstate(ios_base::badbit, true);
			}
		ios::setstate(state);
		return *this;
	}
	template <class N>
	own &small(N &value, long least, long most)
	{
		int state = ios_base::goodbit;
		long read = 0;
		if (ipfx())
			try {
				use_facet<reader>(ios::getloc()).get(place(ios::rdbuf()), place(nullptr), *this, state, read);
				if (state & ios_base::failbit || read < least || read > most)
					state |= ios_base::failbit;
				else
					value = N(read);
			} catch (...) {
				ios::setstate(ios_base::badbit, true);
			}
		ios::setstate(state);
		return *this;
	}

	streamsize count_;
};

template <class E, class T>
struct raven_reading {
	typedef basic_istream<E, T> stream;
	static void spaces(stream &from) { from.spaces(ios_base::eofbit); }
	static stream &letter(stream &from, E &to)
	{
		int state = ios_base::goodbit;
		if (from.ipfx())
			try {
				const typename T::int_type read = from.rdbuf()->sbumpc();
				if (T::eq_int_type(T::eof(), read))
					state |= ios_base::eofbit | ios_base::failbit;
				else
					to = T::to_char_type(read);
			} catch (...) {
				from.setstate(ios_base::badbit, true);
			}
		from.setstate(state);
		return from;
	}
	static stream &word(stream &from, E *to)
	{
		int state = ios_base::goodbit;
		const E *const begin = to;
		if (from.ipfx())
			try {
				const ctype<E> &letters = use_facet<ctype<E>>(from.getloc());
				streamsize room = from.width() > 0 ? from.width() : streamsize(size_t(-1) / 2 / sizeof(E));
				for (typename T::int_type read = from.rdbuf()->sgetc(); --room > 0; read = from.rdbuf()->snextc()) {
					if (T::eq_int_type(T::eof(), read)) {
						state |= ios_base::eofbit;
						break;
					}
					if (letters.is(ctype_base::space, T::to_char_type(read)) || !read)
						break;
					*to++ = T::to_char_type(read);
				}
			} catch (...) {
				from.setstate(ios_base::badbit, true);
			}
		*to = E(0);
		from.width(0);
		from.setstate(to == begin ? state | ios_base::failbit : state);
		return from;
	}
	template <class A>
	static stream &word(stream &from, basic_string<E, T, A> &to)
	{
		int state = ios_base::goodbit;
		bool any = false;
		if (from.ipfx())
			try {
				const ctype<E> &letters = use_facet<ctype<E>>(from.getloc());
				to.erase();
				size_t room = from.width() > 0 && size_t(from.width()) < to.max_size() ? from.width() : to.max_size();
				for (typename T::int_type read = from.rdbuf()->sgetc(); room; --room, read = from.rdbuf()->snextc()) {
					if (T::eq_int_type(T::eof(), read)) {
						state |= ios_base::eofbit;
						break;
					}
					if (letters.is(ctype_base::space, T::to_char_type(read)))
						break;
					to.append(1, T::to_char_type(read));
					any = true;
				}
			} catch (...) {
				from.setstate(ios_base::badbit, true);
			}
		from.width(0);
		from.setstate(any ? state : state | ios_base::failbit);
		return from;
	}
	template <class A>
	static stream &line(stream &from, basic_string<E, T, A> &to, E end)
	{
		int state = ios_base::goodbit;
		bool any = false;
		to.erase();
		if (from.ipfx(true))
			try {
				for (typename T::int_type read = from.rdbuf()->sgetc();; read = from.rdbuf()->snextc()) {
					if (T::eq_int_type(T::eof(), read)) {
						state |= ios_base::eofbit;
						break;
					}
					if (T::eq(T::to_char_type(read), end)) {
						any = true;
						from.rdbuf()->sbumpc();
						break;
					}
					if (to.size() >= to.max_size()) {
						state |= ios_base::failbit;
						break;
					}
					to.append(1, T::to_char_type(read));
					any = true;
				}
			} catch (...) {
				from.setstate(ios_base::badbit, true);
			}
		from.setstate(any ? state : state | ios_base::failbit);
		return from;
	}
};

template <class E, class T = char_traits<E>>
class EXPORT basic_iostream : public basic_istream<E, T>, public basic_ostream<E, T> {
public:
	explicit basic_iostream(basic_streambuf<E, T> *with) : basic_istream<E, T>(with, false), basic_ostream<E, T>(with, false, false) {}
	basic_iostream(const basic_iostream &other) = default;
	basic_iostream &operator=(const basic_iostream &other) = default;
	virtual ~basic_iostream() {}
};

/* A file of the C library, which keeps the characters read ahead and those not yet written. */
template <class E, class T = char_traits<E>>
class EXPORT basic_filebuf : public basic_streambuf<E, T> {
public:
	typedef basic_filebuf<E, T> own;
	typedef basic_streambuf<E, T> base;
	typedef typename T::int_type I;
	typedef codecvt<E, char, mbstate_t> codes;

	basic_filebuf(FILE *file = nullptr) : local_(_Noinit) { _Init(file, _Newfl); }
	basic_filebuf(_Uninitialized) : base(_Noinit), local_(_Noinit) { _Init(nullptr, _Newfl); }
	basic_filebuf(const own &other) = default;
	own &operator=(const own &other) = default;
	virtual ~basic_filebuf()
	{
		if (closes_)
			close();
		delete pending_;
	}
	bool is_open() const { return file_ != nullptr; }
	own *open(const char *name, int mode)
	{
		if (file_)
			return nullptr;
		FILE *const file = __Fiopen(name, mode);
		if (!file)
			return nullptr;
		_Init(file, _Openfl);
		_Initcvt();
		return this;
	}
	own *open(const char *name, short mode) { return open(name, int(mode)); }
	own *close()
	{
		if (!file_ || fclose(file_))
			return nullptr;
		_Init(nullptr, _Closefl);
		return this;
	}

protected:
	enum _Initfl { _Newfl, _Openfl, _Closefl };
	void _Init(FILE *file, _Initfl why)
	{
		static mbstate_t _Stinit;
		if (why == _Newfl) {
			new (&local_) locale;
			pending_ = nullptr;
		}
		closes_ = why == _Openfl;
		base::_Init();
		delete pending_;
		pending_ = nullptr;
		file_ = file;
		codes_ = nullptr;
		first_state_ = state_ = _Stinit;
	}
	void _Initcvt()
	{
		codes_ = &use_facet<codes>(base::getloc());
		local_ = base::getloc();
		if (codes_->always_noconv())
			codes_ = nullptr;
		else if (!pending_)
			pending_ = new string;
	}
	virtual I overflow(I letter = T::eof())
	{
		if (T::eq_int_type(T::eof(), letter))
			return T::not_eof(letter);
		if (!file_)
			return T::eof();
		const E value = T::to_char_type(letter);
		if (!codes_)
			return raven_write(file_, value) ? letter : T::eof();
		char bytes[16], *end;
		const E *next;
		switch (codes_->out(state_, &value, &value + 1, next, bytes, bytes + sizeof bytes, end)) {
		case codecvt_base::noconv: return raven_write(file_, value) ? letter : T::eof();
		case codecvt_base::error: return T::eof();
		default:
			for (const char *at = bytes; at != end; ++at)
				if (!raven_write(file_, *at))
					return T::eof();
			return letter;
		}
	}
	virtual I pbackfail(I letter = T::eof())
	{
		E *const next = base::gptr();
		if (next && base::eback() < next && (T::eq_int_type(T::eof(), letter) || T::eq_int_type(T::to_int_type(next[-1]), letter))) {
			base::_Gndec();
			return T::not_eof(letter);
		}
		if (!file_ || T::eq_int_type(T::eof(), letter))
			return T::eof();
		if (!codes_)
			return raven_unread(file_, T::to_char_type(letter)) ? letter : T::eof();
		if (!pending_->size())
			return T::eof();
		for (size_t at = pending_->size(); at--;)
			raven_unread(file_, (*static_cast<const string *>(pending_))[at]);
		pending_->erase();
		state_ = first_state_;
		return letter;
	}
	virtual I underflow()
	{
		if (base::gptr() && base::gptr() < base::egptr())
			return T::to_int_type(*base::gptr());
		const I letter = uflow();
		if (!T::eq_int_type(T::eof(), letter))
			own::pbackfail(letter);
		return letter;
	}
	virtual I uflow()
	{
		if (base::gptr() && base::gptr() < base::egptr())
			return T::to_int_type(*base::_Gninc());
		if (!file_)
			return T::eof();
		E value;
		if (!codes_)
			return raven_read(file_, value) ? T::to_int_type(value) : T::eof();
		first_state_ = state_;
		pending_->erase();
		for (char byte; raven_read(file_, byte);) {
			pending_->append(1, byte);
			const string &bytes = *pending_;
			const char *next;
			E *end;
			state_ = first_state_;
			switch (codes_->in(state_, bytes.c_str(), bytes.c_str() + bytes.size(), next, &value, &value + 1, end)) {
			case codecvt_base::noconv: return T::to_int_type(E(static_cast<unsigned char>(byte)));
			case codecvt_base::error: return T::eof();
			default:
				if (end != &value)
					return T::to_int_type(value);
			}
		}
		return T::eof();
	}
	virtual streampos seekoff(streamoff offset, ios_base::seekdir way, int = ios_base::in | ios_base::out)
	{
		fpos_t place;
		if (!file_ || fseek(file_, long(offset), way) || fgetpos(file_, &place))
			return streampos(-1);
		return streampos(state_, place);
	}
	virtual streampos seekpos(streampos to, int = ios_base::in | ios_base::out)
	{
		fpos_t place = to.get_fpos_t();
		const streamoff offset = streamoff(to) - streamoff(place);
		if (!file_ || fsetpos(file_, &place) || (offset && fseek(file_, long(offset), ios_base::cur)) || fgetpos(file_, &place))
			return streampos(-1);
		state_ = to.state();
		return streampos(state_, place);
	}
	virtual base *setbuf(E *buffer, streamsize count)
	{
		enum { WHOLE = 0, NONE = 4 };
		return !file_ || setvbuf(file_, reinterpret_cast<char *>(buffer), !buffer && !count ? NONE : WHOLE, count * sizeof(E)) ? nullptr : this;
	}
	virtual int sync() { return !file_ || !fflush(file_) ? 0 : -1; }

private:
	const codes *codes_;
	mbstate_t first_state_, state_;
	string *pending_;
	bool closes_;
	locale local_;
	FILE *file_;
};

template <class E, class T = char_traits<E>, class A = allocator<E>>
class EXPORT basic_stringbuf : public basic_streambuf<E, T> {
public:
	typedef basic_streambuf<E, T> base;
	typedef typename T::int_type I;
	typedef basic_string<E, T, A> text;

	explicit basic_stringbuf(int which = ios_base::in | ios_base::out) { _Init(nullptr, 0, _Mode(which)); }
	explicit basic_stringbuf(const text &from, int which = ios_base::in | ios_base::out) { _Init(from.c_str(), from.size(), _Mode(which)); }
	basic_stringbuf(const basic_stringbuf &other) = default;
	basic_stringbuf &operator=(const basic_stringbuf &other) = default;
	virtual ~basic_stringbuf() { _Tidy(); }
	text str() const
	{
		if (!(mode_ & NO_WRITE) && base::pptr()) {
			const E *const end = high_ && base::pptr() < high_ ? high_ : base::pptr();
			return text(base::pbase(), end - base::pbase(), allocator_);
		}
		if (!(mode_ & NO_READ) && base::gptr())
			return text(base::eback(), base::egptr() - base::eback(), allocator_);
		return text(allocator_);
	}
	void str(const text &from)
	{
		_Tidy();
		_Init(from.c_str(), from.size(), mode_);
	}

protected:
	virtual I overflow(I letter = T::eof())
	{
		if (mode_ & ALLOCATED && mode_ & APPEND && base::pptr() && high_ && base::pptr() < high_)
			base::pbump(int(high_ - base::pptr()));
		if (T::eq_int_type(T::eof(), letter))
			return T::not_eof(letter);
		if (mode_ & NO_WRITE)
			return T::eof();
		if (base::pptr() && base::pptr() < base::epptr()) {
			*base::_Pninc() = T::to_char_type(letter);
			return letter;
		}
		const size_t before = base::pptr() ? base::epptr() - base::eback() : 0, written = base::pptr() ? base::pptr() - base::eback() : 0,
			read = base::gptr() ? base::gptr() - base::eback() : 0;
		size_t room = before / 2 < LEAST ? before + LEAST : before + before / 2;
		E *const made = allocator_.allocate(room), *const old = base::eback();
		if (before)
			T::copy(made, old, before);
		if (mode_ & ALLOCATED)
			allocator_.deallocate(old, before);
		mode_ |= ALLOCATED;
		base::setp(made, made + written, made + room);
		if (!before || mode_ & NO_READ)
			base::setg(made, nullptr, made);
		else
			base::setg(made, made + read, made + written + 1);
		if (mode_ & NO_READ)
			base::setg(made, made, made);
		else if (!before)
			base::setg(made, made, made + 1);
		high_ = made + written;
		*base::_Pninc() = T::to_char_type(letter);
		return letter;
	}
	virtual I pbackfail(I letter = T::eof())
	{
		if (!base::gptr() || base::gptr() <= base::eback()
			|| (!T::eq_int_type(T::eof(), letter) && !T::eq(T::to_char_type(letter), base::gptr()[-1]) && mode_ & NO_WRITE))
			return T::eof();
		base::gbump(-1);
		if (!T::eq_int_type(T::eof(), letter))
			*base::gptr() = T::to_char_type(letter);
		return T::not_eof(letter);
	}
	virtual I underflow()
	{
		if (!base::gptr())
			return T::eof();
		if (base::gptr() < base::egptr())
			return T::to_int_type(*base::gptr());
		if (mode_ & NO_READ || !base::pptr() || (base::pptr() <= base::gptr() && (!high_ || high_ <= base::gptr())))
			return T::eof();
		if (!high_ || high_ < base::pptr())
			high_ = base::pptr();
		base::setg(base::eback(), base::gptr(), high_);
		return T::to_int_type(*base::gptr());
	}
	virtual streampos seekoff(streamoff offset, ios_base::seekdir way, int which = ios_base::in | ios_base::out)
	{
		if (base::pptr() && (!high_ || high_ < base::pptr()))
			high_ = base::pptr();
		E *const begin = base::eback();
		const bool reads = which & ios_base::in && base::gptr(), writes = which & ios_base::out && base::pptr();
		if (!reads && !writes)
			return streampos(-1);
		E *const end = high_ && !(mode_ & NO_WRITE) ? high_ : base::egptr();
		if (way == ios_base::end)
			offset += streamoff(end - begin);
		else if (way == ios_base::cur) {
			if (reads && writes)
				return streampos(-1);
			offset += streamoff((reads ? base::gptr() : base::pptr()) - begin);
		} else if (way != ios_base::beg)
			return streampos(-1);
		if (offset < 0 || offset > streamoff(end - begin))
			return streampos(-1);
		if (reads)
			base::setg(begin, begin + offset, base::egptr() < begin + offset ? begin + offset : base::egptr());
		if (writes)
			base::setp(base::pbase(), begin + offset, base::epptr());
		return streampos(offset);
	}
	virtual streampos seekpos(streampos to, int which = ios_base::in | ios_base::out)
	{
		return streamoff(to) == -1 ? streampos(-1) : seekoff(streamoff(to), ios_base::beg, which);
	}
	void _Init(const E *from, size_t count, int mode)
	{
		base::_Init();
		high_ = nullptr;
		saved_ = nullptr;
		mode_ = mode;
		spare_ = 0;
		if (!count || (mode_ & (NO_READ | NO_WRITE)) == (NO_READ | NO_WRITE))
			return;
		E *const made = allocator_.allocate(count);
		T::copy(made, from, count);
		high_ = made + count;
		base::setg(made, made, mode_ & NO_READ ? made : high_);
		if (!(mode_ & NO_WRITE))
			base::setp(made, mode_ & AT_END ? high_ : made, high_);
		mode_ |= ALLOCATED;
	}
	void _Tidy()
	{
		if (mode_ & ALLOCATED)
			allocator_.deallocate(base::eback(), (base::pptr() ? base::epptr() : base::egptr()) - base::eback());
		base::setg(nullptr, nullptr, nullptr);
		base::setp(nullptr, nullptr);
		high_ = nullptr;
		mode_ &= ~ALLOCATED;
	}

private:
	enum { ALLOCATED = 1, NO_WRITE = 2, NO_READ = 4, APPEND = 8, AT_END = 16, LEAST = 32 };
	int _Mode(int which)
	{
		return (which & ios_base::in ? 0 : NO_READ) | (which & ios_base::out ? 0 : NO_WRITE) | (which & ios_base::app ? APPEND : 0);
	}
	E *saved_, *high_;
	int mode_, spare_;
	A allocator_;
};

#define FILE_STREAM(name, kind, start, default_mode, added) \
	template <class E, class T = char_traits<E>> \
	class EXPORT name : public kind<E, T> { \
	public: \
		typedef basic_ios<E, T> ios; \
		name() : kind<E, T> start {} \
		explicit name(const char *path, int mode = default_mode) : kind<E, T> start { open(path, mode); } \
		name(const name &other) = default; \
		name &operator=(const name &other) = default; \
		virtual ~name() {} \
		basic_filebuf<E, T> *rdbuf() const { return const_cast<basic_filebuf<E, T> *>(&buffer_); } \
		bool is_open() const { return buffer_.is_open(); } \
		void open(const char *path, int mode = default_mode) \
		{ \
			if (!buffer_.open(path, (mode) | (added))) \
				ios::setstate(ios_base::failbit); \
		} \
		void open(const char *path, short mode) { open(path, int(mode)); } \
		void close() \
		{ \
			if (!buffer_.close()) \
				ios::setstate(ios_base::failbit); \
		} \
\
	private: \
		basic_filebuf<E, T> buffer_; \
	};
FILE_STREAM(basic_ifstream, basic_istream, (&buffer_), ios_base::in, ios_base::in)
FILE_STREAM(basic_ofstream, basic_ostream, (&buffer_), ios_base::out | ios_base::trunc, ios_base::out)
FILE_STREAM(basic_fstream, basic_iostream, (&buffer_), ios_base::in | ios_base::out, 0)
#undef FILE_STREAM

#define STRING_STREAM(name, kind, default_mode, added) \
	template <class E, class T = char_traits<E>, class A = allocator<E>> \
	class EXPORT name : public kind<E, T> { \
	public: \
		typedef basic_string<E, T, A> text; \
		explicit name(int mode = default_mode) : kind<E, T>(&buffer_), buffer_((mode) | (added)) {} \
		explicit name(const text &from, int mode = default_mode) : kind<E, T>(&buffer_), buffer_(from, (mode) | (added)) {} \
		name(const name &other) = default; \
		name &operator=(const name &other) = default; \
		virtual ~name() {} \
		basic_stringbuf<E, T, A> *rdbuf() const { return const_cast<basic_stringbuf<E, T, A> *>(&buffer_); } \
		text str() const { return buffer_.str(); } \
		void str(const text &from) { buffer_.str(from); } \
\
	private: \
		basic_stringbuf<E, T, A> buffer_; \
	};
STRING_STREAM(basic_istringstream, basic_istream, ios_base::in, ios_base::in)
STRING_STREAM(basic_ostringstream, basic_ostream, ios_base::out, ios_base::out)
STRING_STREAM(basic_stringstream, basic_iostream, ios_base::in | ios_base::out, 0)
#undef STRING_STREAM

/* The older texts in memory, which work in an array of the program. */
class EXPORT strstreambuf : public basic_streambuf<char> {
public:
	typedef basic_streambuf<char> base;
	typedef char_traits<char> T;
	/* The two a program asks for are put there by its own code. */
	enum { ALLOCATED = 1, CONSTANT = 2, DYNAMIC = 4, FROZEN = 8 };
	explicit strstreambuf(char *text, int room, char *end) { _Init(room, text, end); }
	virtual ~strstreambuf();
	void freeze(bool frozen = true);

protected:
	virtual int overflow(int letter = -1);
	virtual int pbackfail(int letter = -1);
	virtual int underflow();
	virtual streampos seekoff(streamoff offset, ios_base::seekdir way, int which = ios_base::in | ios_base::out);
	virtual streampos seekpos(streampos to, int which = ios_base::in | ios_base::out);
	void _Init(int room = 0, char *text = nullptr, char *end = nullptr, int mode = 0);
	void _Tidy();

private:
	char *saved_, *high_;
	int least_, mode_;
	void *(__cdecl *allocate_)(size_t);
	void(__cdecl *release_)(void *);
};

class istrstream : public basic_istream<char> {
public:
	EXPORT virtual ~istrstream();

private:
	strstreambuf buffer_;
};

class ostrstream : public basic_ostream<char> {
public:
	EXPORT ostrstream(char *text, streamsize room, int mode = ios_base::out);
	EXPORT virtual ~ostrstream();

private:
	strstreambuf buffer_;
};

class strstream : public basic_iostream<char> {
public:
	EXPORT strstream(char *text, streamsize room, int mode = ios_base::in | ios_base::out);
	EXPORT virtual ~strstream();

private:
	strstreambuf buffer_;
};

typedef basic_ios<char> ios;
typedef basic_ios<wchar_t> wios;
typedef basic_istream<char> istream;
typedef basic_istream<wchar_t> wistream;
typedef basic_ostream<char> ostream;
typedef basic_ostream<wchar_t> wostream;
typedef basic_iostream<char> iostream;
typedef basic_iostream<wchar_t> wiostream;
typedef basic_streambuf<char> streambuf;
typedef basic_streambuf<wchar_t> wstreambuf;
typedef basic_filebuf<char> filebuf;
typedef basic_filebuf<wchar_t> wfilebuf;
typedef basic_ifstream<char> ifstream;
typedef basic_ifstream<wchar_t> wifstream;
typedef basic_ofstream<char> ofstream;
typedef basic_ofstream<wchar_t> wofstream;
typedef basic_fstream<char> fstream;
typedef basic_fstream<wchar_t> wfstream;
typedef basic_stringbuf<char> stringbuf;
typedef basic_stringbuf<wchar_t> wstringbuf;
typedef basic_istringstream<char> istringstream;
typedef basic_istringstream<wchar_t> wistringstream;
typedef basic_ostringstream<char> ostringstream;
typedef basic_ostringstream<wchar_t> wostringstream;
typedef basic_stringstream<char> stringstream;
typedef basic_stringstream<wchar_t> wstringstream;

extern EXPORT istream cin;
extern EXPORT ostream cout, cerr, clog;
extern EXPORT wistream wcin;
extern EXPORT wostream wcout, wcerr, wclog;

}

#pragma vtordisp(pop)
