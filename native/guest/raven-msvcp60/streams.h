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
